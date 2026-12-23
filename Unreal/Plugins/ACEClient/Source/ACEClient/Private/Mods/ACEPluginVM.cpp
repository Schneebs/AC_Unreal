#include "ACEPluginVM.h"
#include "ACEClassicLootIndex.h"
#include "ACEPluginVTOptions.h"
#include "ACEPluginQuests.h"
#include "ACEPluginGlobals.h"
#include "ACEPluginLandscape.h"
#include "ACEDatSubsystem.h"
#include "Mods/ACEPluginFiles.h"
#include "ACEProfiling.h"
#include "ACEVTRegex.h"
#include "ACEVTProfile.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include <string_view>
extern "C" {
#include "Lua/lua.h"
#include "Lua/lauxlib.h"
#include "Lua/lualib.h"
}

namespace
{
    int PlainContains(lua_State* L)
    {
        size_t HayLength=0,NeedleLength=0;
        const char* Hay=luaL_checklstring(L,1,&HayLength);const char* Needle=luaL_checklstring(L,2,&NeedleLength);
        if(HayLength>4096||NeedleLength>256)return luaL_error(L,"contains text exceeds 4096/256 bytes");
        lua_pushboolean(L,std::string_view(Hay,HayLength).find(std::string_view(Needle,NeedleLength))!=std::string_view::npos);
        return 1;
    }
    int PlainFind(lua_State* L)
    {
        size_t HayLength=0,NeedleLength=0;
        const char* Hay=luaL_checklstring(L,1,&HayLength);const char* Needle=luaL_checklstring(L,2,&NeedleLength);
        if(HayLength>16384||NeedleLength>8192)return luaL_error(L,"findplain text exceeds 16384/8192 bytes");
        const lua_Integer Start=luaL_optinteger(L,3,1);
        const size_t Offset=Start<=1?0:size_t(FMath::Min<lua_Integer>(Start-1,lua_Integer(HayLength)+1));
        const size_t Found=std::string_view(Hay,HayLength).find(std::string_view(Needle,NeedleLength),Offset);
        if(Found==std::string_view::npos)lua_pushnil(L);else lua_pushinteger(L,lua_Integer(Found)+1);
        return 1;
    }
    FString LuaError(lua_State* L)
    { return lua_type(L,-1)==LUA_TSTRING ? FString(UTF8_TO_TCHAR(lua_tostring(L,-1))) : TEXT("Plugin raised a non-text error"); }
    int StoreTick(lua_State* L)
    { const int Ref=luaL_ref(L,LUA_REGISTRYINDEX); lua_pushinteger(L,Ref); return 1; }
    thread_local int Instructions=0;
    thread_local double RegexWork=0;
    void Budget(lua_State* L, lua_Debug*)
    {
        Instructions+=1000;
        if(Instructions>=250000)luaL_error(L,"plugin instruction budget exceeded");
    }
    // Cooperative checkpoint, not an extension of the hard sandbox quota.
    // Leave room to finish one bounded condition and return an intent.
    int WorkAvailable(lua_State* L)
    {
        lua_pushboolean(L,Instructions<200000&&RegexWork<.005);
        return 1;
    }
    thread_local int SpellIndexWork=0;
    double NumberField(lua_State* L,int Index,const char* Key,double Default=0)
    {lua_getfield(L,Index,Key);const double Value=lua_isnumber(L,-1)?lua_tonumber(L,-1):Default;lua_pop(L,1);return Value;}
    bool NotFalse(lua_State* L,int Index,const char* Key)
    {lua_getfield(L,Index,Key);const bool Value=lua_isnil(L,-1)||lua_toboolean(L,-1);lua_pop(L,1);return Value;}
    bool BoolField(lua_State* L,int Index,const char* Key)
    {lua_getfield(L,Index,Key);const bool Value=lua_toboolean(L,-1)!=0;lua_pop(L,1);return Value;}
    void AppendSpell(lua_State* L,int Array,int Spell)
    {lua_pushvalue(L,Spell);lua_rawseti(L,Array,lua_rawlen(L,Array)+1);}
    // Index snapshot tables without copying spell records or spending the Lua
    // instruction quota repeatedly walking the full book. Native work is also
    // bounded per decision; arbitrary plugins cannot bypass the work limit.
    int SpellIndex(lua_State* L)
    {
        luaL_checktype(L,1,LUA_TTABLE);luaL_checktype(L,2,LUA_TTABLE);luaL_checktype(L,5,LUA_TTABLE);
        const double Now=luaL_checknumber(L,3),Margin=luaL_checknumber(L,4);
        // Only an explicit server exemption bypasses component validation.
        const bool ComponentsRequired=lua_type(L,6)!=LUA_TBOOLEAN||lua_toboolean(L,6);
        const size_t Count=lua_rawlen(L,1),Inventory=lua_rawlen(L,2);
        if(Count>16384||Inventory>4096)return luaL_error(L,"spell index exceeds snapshot limit");
        lua_newtable(L);const int Supplies=lua_gettop(L);
        for(size_t I=1;I<=Inventory;++I)
        {
            if(++SpellIndexWork>131072)return luaL_error(L,"spell index work limit exceeded");
            lua_rawgeti(L,2,I);const int Item=lua_gettop(L);luaL_checktype(L,Item,LUA_TTABLE);
            lua_getfield(L,Item,"name");
            if(lua_type(L,-1)==LUA_TSTRING)
            {
                lua_pushvalue(L,-1);lua_rawget(L,Supplies);const double Old=lua_tonumber(L,-1);lua_pop(L,1);
                lua_pushnumber(L,Old+NumberField(L,Item,"count",1));lua_rawset(L,Supplies);
            }
            else lua_pop(L,1);
            lua_pop(L,1);
        }
        lua_newtable(L);const int ById=lua_gettop(L);
        lua_newtable(L);const int Supplied=lua_gettop(L);
        lua_newtable(L);const int Usable=lua_gettop(L);int UsableCount=0;
        // The fourth result partitions the same records, retaining their order
        // and every tier. Policy still chooses the spell; these are only views.
        // Buff candidates deliberately retain blocked spells so the policy can
        // explain missing components/skills and honor its separate buff margin.
        lua_newtable(L);const int Groups=lua_gettop(L);
        lua_newtable(L);const int Buffs=lua_gettop(L);
        lua_newtable(L);const int InstantSelf=lua_gettop(L);
        lua_newtable(L);const int Offense=lua_gettop(L);
        lua_newtable(L);const int OtherBuffs=lua_gettop(L);
        lua_newtable(L);const int Categories=lua_gettop(L);
        for(size_t I=1;I<=Count;++I)
        {
            if(++SpellIndexWork>131072)return luaL_error(L,"spell index work limit exceeded");
            lua_rawgeti(L,1,I);const int Spell=lua_gettop(L);luaL_checktype(L,Spell,LUA_TTABLE);
            lua_getfield(L,Spell,"id");const int Id=lua_gettop(L);luaL_checktype(L,Id,LUA_TNUMBER);
            lua_pushvalue(L,Id);lua_pushvalue(L,Spell);lua_rawset(L,ById);
            bool HasSupply=!ComponentsRequired||NotFalse(L,Spell,"components_known");
            lua_getfield(L,Spell,"components");
            // New snapshots include the full personalized/focused formula.
            // Keep scarab-only snapshots compatible with older policy fixtures.
            if(lua_isnil(L,-1)){lua_pop(L,1);lua_getfield(L,Spell,"scarabs");}
            if(ComponentsRequired&&HasSupply&&lua_istable(L,-1))
            {
                lua_pushnil(L);
                while(lua_next(L,-2))
                {
                    if(++SpellIndexWork>131072)return luaL_error(L,"spell index work limit exceeded");
                    const double Required=luaL_checknumber(L,-1);lua_pushvalue(L,-2);lua_rawget(L,Supplies);
                    HasSupply&=lua_tonumber(L,-1)>=Required;lua_pop(L,2);
                }
            }
            lua_pop(L,1);lua_pushvalue(L,Id);lua_pushboolean(L,HasSupply);lua_rawset(L,Supplied);
            lua_pushvalue(L,Id);lua_rawget(L,5);const double Unavailable=lua_tonumber(L,-1);lua_pop(L,1);
            const bool Known=NotFalse(L,Spell,"known"),Beneficial=BoolField(L,Spell,"beneficial"),Caster=BoolField(L,Spell,"caster_target"),SelfBuff=BoolField(L,Spell,"self_buff");
            const double Duration=NumberField(L,Spell,"duration");
            if(Known&&(SelfBuff||(Beneficial&&NumberField(L,Spell,"school")==3&&Duration>0)))AppendSpell(L,Buffs,Spell);
            if(HasSupply&&Known&&Now>=Unavailable&&NumberField(L,Spell,"skill")>=NumberField(L,Spell,"power")+Margin)
            {
                lua_pushvalue(L,Spell);lua_rawseti(L,Usable,++UsableCount);
                if(Caster&&Duration==0)AppendSpell(L,InstantSelf,Spell);
                if(!Beneficial)AppendSpell(L,Offense,Spell);
                if(Beneficial&&!Caster&&!SelfBuff&&Duration>0)AppendSpell(L,OtherBuffs,Spell);
                lua_getfield(L,Spell,"category");
                if(lua_isnumber(L,-1))
                {
                    lua_pushvalue(L,-1);lua_rawget(L,Categories);
                    if(lua_isnil(L,-1))
                    {lua_pop(L,1);lua_newtable(L);lua_pushvalue(L,-2);lua_pushvalue(L,-2);lua_rawset(L,Categories);}
                    AppendSpell(L,lua_gettop(L),Spell);lua_pop(L,1);
                }
                lua_pop(L,1);
            }
            lua_pop(L,2);
        }
        lua_setfield(L,Groups,"by_category");lua_setfield(L,Groups,"other_buffs");
        lua_setfield(L,Groups,"offense");lua_setfield(L,Groups,"instant_self");lua_setfield(L,Groups,"buffs");
        return 4;
    }
    void PushJson(lua_State* L, const FJsonValue* V, int Depth);
    void PushObject(lua_State* L, const FJsonObject* O, int Depth)
    {
        if(Depth>64){luaL_error(L,"Plugin data nesting exceeds 64 levels");return;}
        luaL_checkstack(L,4,"plugin object nesting");
        lua_createtable(L,0,O?O->Values.Num():0);
        if(!O)return;
        for (const auto& Pair : O->Values)
        {
            PushJson(L, Pair.Value.Get(), Depth + 1);
            lua_setfield(L, -2, TCHAR_TO_UTF8(*Pair.Key));
        }
    }
    void PushJson(lua_State* L, const FJsonValue* V, int Depth)
    {
        if(Depth>64){luaL_error(L,"Plugin data nesting exceeds 64 levels");return;}
        luaL_checkstack(L,4,"plugin value nesting");
        if (!V) { lua_pushnil(L); return; }
        switch (V->Type)
        {
        case EJson::Boolean: lua_pushboolean(L, V->AsBool()); break;
        case EJson::Number: lua_pushnumber(L, V->AsNumber()); break;
        case EJson::String: lua_pushstring(L, TCHAR_TO_UTF8(*V->AsString())); break;
        case EJson::Object: PushObject(L, V->AsObject().Get(), Depth); break;
        case EJson::Array:
            lua_createtable(L,V->AsArray().Num(),0);
            for (int I = 0; I < V->AsArray().Num(); ++I) { PushJson(L, V->AsArray()[I].Get(), Depth + 1); lua_rawseti(L, -2, I + 1); }
            break;
        default: lua_pushnil(L);
        }
    }
    int PushArgument(lua_State* L);
    struct FRegexPair {TArray<ANSICHAR> Key,Value;};
    int PushRegexCaptures(lua_State* L)
    {
        const auto* Pairs=static_cast<const TArray<FRegexPair>*>(lua_touserdata(L,1));
        lua_createtable(L,0,Pairs->Num());
        for(const auto& Pair:*Pairs)
        {
            lua_pushlstring(L,Pair.Key.GetData(),Pair.Key.Num());
            lua_pushlstring(L,Pair.Value.GetData(),Pair.Value.Num());
            lua_rawset(L,-3);
        }
        return 1;
    }
    int RunRegexTest(lua_State* L, bool ReturnFailure)
    {
        size_t TextBytes=0,PatternBytes=0;const char* Text=luaL_checklstring(L,1,&TextBytes);const char* Pattern=luaL_checklstring(L,2,&PatternBytes);
        if(TextBytes>16384||PatternBytes>8192||RegexWork>.02)
        {
            if(ReturnFailure){lua_pushnil(L);return 1;}
            return luaL_error(L,"Regex input or work exceeds limit");
        }
        bool Failed=false,Found=false;
        {
            const double Start=FPlatformTime::Seconds();FString Error;
            Found=ACEVTRegex::Test(UTF8_TO_TCHAR(Pattern),UTF8_TO_TCHAR(Text),Error);
            RegexWork+=FPlatformTime::Seconds()-Start;Failed=!Error.IsEmpty()||RegexWork>.02;
        }
        if(Failed && ReturnFailure){lua_pushnil(L);return 1;}
        if(Failed)return luaL_error(L,"Regex failed or exceeded per-tick work limit");
        lua_pushboolean(L,Found);return 1;
    }
    int RegexTest(lua_State* L){return RunRegexTest(L,false);}
    int TryRegexTest(lua_State* L){return RunRegexTest(L,true);}
    int RunRegexMatch(lua_State* L, bool WholeMatch)
    {
        size_t TextBytes=0,PatternBytes=0;const char* Text=luaL_checklstring(L,1,&TextBytes);const char* Pattern=luaL_checklstring(L,2,&PatternBytes);
        if(TextBytes>16384||PatternBytes>8192||(WholeMatch&&RegexWork>.02))
        {
            if(WholeMatch){lua_pushnil(L);return 1;}
            return luaL_error(L,"Regex input exceeds limit");
        }
        // C++ temporaries are destroyed before raising the Lua longjmp exception.
        bool Failed=false;int Result=0;
        {
            const double Start=FPlatformTime::Seconds();ACEVTRegex::FCaptures Groups;FString Error;
            const bool Found=ACEVTRegex::Match(UTF8_TO_TCHAR(Pattern),UTF8_TO_TCHAR(Text),Groups,Error);
            RegexWork+=FPlatformTime::Seconds()-Start;Failed=!Error.IsEmpty()||RegexWork>.02;
            if(!Failed)
            {
                if(WholeMatch && !Found)lua_pushboolean(L,false);
                else if(!Found)lua_pushnil(L);
                else
                {
                    // JSON's FString keys fold case. Build the capture table
                    // directly so groups named x and X remain distinct. Keep
                    // UTF-8 storage outside pcall's longjmp boundary.
                    TArray<FRegexPair> Pairs;
                    for(const auto& Group:Groups)
                    {
                        auto& Pair=Pairs.AddDefaulted_GetRef();
                        FTCHARToUTF8 Key(*Group.Key),Value(*Group.Value);
                        Pair.Key.Append(Key.Get(),Key.Length());Pair.Value.Append(Value.Get(),Value.Length());
                    }
                    lua_pushcfunction(L,PushRegexCaptures);lua_pushlightuserdata(L,&Pairs);
                    Failed=lua_pcall(L,1,1,0)!=LUA_OK;
                }
                Result=1;
            }
        }
        if(Failed && WholeMatch){lua_pushnil(L);return 1;}
        if(Failed)return luaL_error(L,"Regex failed or exceeded per-tick work limit");
        if(WholeMatch && lua_istable(L,-1))lua_getfield(L,-1,"0");
        return Result;
    }
    int RegexMatch(lua_State* L){return RunRegexMatch(L,false);}
    int TryRegexMatchText(lua_State* L){return RunRegexMatch(L,true);}
    int CompileCommand(lua_State* L)
    {
        size_t Bytes=0;const char* Text=luaL_checklstring(L,1,&Bytes);if(Bytes>4096)return luaL_error(L,"Command exceeds limit");
        bool Failed=false;
        {TArray<FString> Issues;auto Command=ACEVTProfile::CompileCommand(UTF8_TO_TCHAR(Text),Issues);Failed=Issues.Num()!=0;
         if(!Failed){lua_pushcfunction(L,PushArgument);lua_pushlightuserdata(L,Command.Get());Failed=lua_pcall(L,1,1,0)!=LUA_OK;}}
        if(Failed)return luaL_error(L,"Generated command has no supported native adapter");return 1;
    }
    int DatSpellName(lua_State* L)
    {
        const auto Id = luaL_checkinteger(L, 1);
        const auto* Source = static_cast<TWeakObjectPtr<UACEDatSubsystem>*>(lua_touserdata(L, lua_upvalueindex(1)));
        auto* Dat = Source->Get();
        FString Name;
        uint32 Icon = 0;
        if (!Dat || Id < 0 || Id > MAX_uint32 || !Dat->TryGetSpellInfo(uint32(Id), Name, Icon))
            lua_pushnil(L);
        else
            lua_pushstring(L, TCHAR_TO_UTF8(*Name));
        return 1;
    }
    int DatSpellScarabs(lua_State* L)
    {
        const auto Id=luaL_checkinteger(L,1);
        const auto* Source=static_cast<TWeakObjectPtr<UACEDatSubsystem>*>(lua_touserdata(L,lua_upvalueindex(1)));
        auto* Dat=Source->Get();TMap<FString,int32> Needed;
        if(!Dat||Id<=0||Id>MAX_uint32||!Dat->TryGetPluginSpellScarabs(uint32(Id),Needed)){lua_pushnil(L);return 1;}
        lua_createtable(L,0,Needed.Num());
        for(const auto& Pair:Needed){lua_pushinteger(L,Pair.Value);lua_setfield(L,-2,TCHAR_TO_UTF8(*Pair.Key));}
        return 1;
    }
    int DatComparableSpells(lua_State* L)
    {
        const auto Id=luaL_checkinteger(L,1);
        const auto* Source=static_cast<TWeakObjectPtr<UACEDatSubsystem>*>(lua_touserdata(L,lua_upvalueindex(1)));
        auto* Dat=Source->Get();
        const TArray<uint32> Ids=Dat&&Id>0&&Id<=MAX_uint32?Dat->GetComparableSpells(uint32(Id)):TArray<uint32>();
        lua_createtable(L,Ids.Num(),0);
        for(int32 I=0;I<Ids.Num();++I){lua_pushinteger(L,Ids[I]);lua_rawseti(L,-2,I+1);}
        return 1;
    }
    int DatSpellData(lua_State* L)
    {
        const auto Id = luaL_checkinteger(L, 1);
        const auto* Source = static_cast<TWeakObjectPtr<UACEDatSubsystem>*>(lua_touserdata(L, lua_upvalueindex(1)));
        auto* Dat = Source->Get();
        FString Name, Description;
        uint32 Icon = 0, School = 0, Power = 0, Family = 0, Flags = 0, Caster = 0, Target = 0, Order = 0;
        double Duration = 0;
        if (!Dat || Id < 0 || Id > MAX_uint32 || !Dat->TryGetSpellInfo(uint32(Id), Name, Icon))
        {
            lua_pushnil(L);
            return 1;
        }
        Dat->TryGetSpellDescription(Id, Description);
        Dat->TryGetPluginSpellInfo(Id, School, Power, Family, Flags, Duration);
        Dat->TryGetSpellEffects(Id, Caster, Target);
        Dat->TryGetSpellDisplayOrder(Id, Order);
        uint32 Mana = 0;
        TArray<int32> Formula;
        Dat->TryGetSpellCosts(Id, Mana, Formula);
        uint32 Generation = 0, Type = 0, TargetMask = 0;
        float Speed = 0;
        Dat->TryGetDecalSpellMetadata(Id, Generation, Speed, Type, TargetMask, Duration);
        lua_createtable(L, 0, 24);
        lua_createtable(L, Formula.Num(), 0);
        for (int32 Index = 0; Index < Formula.Num(); ++Index)
        {
            lua_pushinteger(L, Formula[Index]);
            lua_rawseti(L, -2, Index + 1);
        }
        lua_setfield(L, -2, "ComponentIds");
        auto Number = [L](const char* Key, double Value) { lua_pushnumber(L, Value); lua_setfield(L, -2, Key); };
        Number("Mana", Mana);
        Number("TargetMask", TargetMask);
        uint32 RetailFlags=0,RetailTarget=0;bool Projectile=false;
        if(Dat->TryGetRetailSpellTargeting(Id,RetailFlags,RetailTarget,Projectile))Number("RetailTargetType",RetailTarget);
        Number("Generation", Generation);
        Number("Speed", Speed);
        Number("Type", Type);
        Number("IsOffensive", (Flags & 1u) != 0);
        Number("IsDebuff", (Flags & 0x10u) != 0);
        Number("IsUntargetted", (Flags & 8u) != 0);
        lua_pushstring(L, TCHAR_TO_UTF8(UACEDatSubsystem::SpellSchoolName(School))); lua_setfield(L, -2, "School");
        lua_pushstring(L, TCHAR_TO_UTF8(*Name)); lua_setfield(L, -2, "Name");
        lua_pushstring(L, TCHAR_TO_UTF8(*Description)); lua_setfield(L, -2, "Description");
        Number("Id", Id); Number("IconId", Icon); Number("Difficulty", Power); Number("Duration", Duration);
        Number("Family", Family); Number("Flags", Flags); Number("CasterEffect", Caster); Number("TargetEffect", Target);
        Number("SortKey", Order); Number("IsFastWindup", (Flags & 0x4000) != 0);
        Number("IsFellowship", (Flags & 0x2000) != 0); Number("IsIrresistible", (Flags & 4u) != 0);
        return 1;
    }
    template<bool FullRecord>
    int DatComponent(lua_State* L)
    {
        const auto Id = luaL_checkinteger(L, 1);
        const auto* Source = static_cast<TWeakObjectPtr<UACEDatSubsystem>*>(lua_touserdata(L, lua_upvalueindex(1)));
        auto* Dat = Source->Get();
        const auto* Component = Dat && Id >= 0 && Id <= MAX_uint32 ? Dat->FindSpellComponent(uint32(Id)) : nullptr;
        if (!Component)
            lua_pushnil(L);
        else if constexpr (!FullRecord)
            lua_pushstring(L, TCHAR_TO_UTF8(*Component->Name));
        else
        {
            lua_createtable(L, 0, 9);
            auto Number = [L](const char* Key, double Value) { lua_pushnumber(L, Value); lua_setfield(L, -2, Key); };
            auto Text = [L](const char* Key, const FString& Value) { lua_pushstring(L, TCHAR_TO_UTF8(*Value)); lua_setfield(L, -2, Key); };
            Number("Id", Component->ComponentId);
            Number("IconId", Component->IconDid);
            Number("SortKey", static_cast<int32>(Component->Type));
            Number("GestureId", static_cast<int32>(Component->GestureId));
            Number("GestureSpeed", Component->GestureSpeed);
            Number("BurnRate", Component->BurnRate);
            Text("Name", Component->Name);
            Text("Word", Component->SpellWord);
            static const TCHAR* Types[] = {TEXT("Scarab"), TEXT("Herb"), TEXT("Powder"), TEXT("Potion"), TEXT("Talisman"), TEXT("Taper"), TEXT("Pea")};
            Text("Type", Component->Category < UE_ARRAY_COUNT(Types) ? Types[Component->Category] : TEXT("Unknown"));
        }
        return 1;
    }
    int UCMReadOption(lua_State* L)
    {
        if(lua_type(L,1)!=LUA_TSTRING || !lua_istable(L,2) || !lua_istable(L,3)){lua_pushliteral(L,"");return 1;}
        const FString Name=UTF8_TO_TCHAR(lua_tostring(L,1));
        for(const auto& Option:ACEPluginVTOptions::Options)if(Name.Equals(Option.Name,ESearchCase::IgnoreCase))
        {
            // Only look up the requested scalar, checking live meta overrides before the loaded profile.
            auto V=ACEPluginVTOptions::Read(Option,[&](const TCHAR* Key)->TSharedPtr<FJsonValue>
            {
                for(int Table:{3,2})
                {
                    lua_getfield(L,Table,TCHAR_TO_UTF8(Key));
                    TSharedPtr<FJsonValue> Result;
                    switch(lua_type(L,-1))
                    {
                    case LUA_TBOOLEAN:Result=MakeShared<FJsonValueBoolean>(lua_toboolean(L,-1)!=0);break;
                    case LUA_TNUMBER:Result=MakeShared<FJsonValueNumber>(lua_tonumber(L,-1));break;
                    case LUA_TSTRING:Result=MakeShared<FJsonValueString>(UTF8_TO_TCHAR(lua_tostring(L,-1)));break;
                    }
                    lua_pop(L,1);if(Result)return Result;
                }
                return nullptr;
            });
            if(V && V->Type==EJson::Boolean){lua_pushinteger(L,V->AsBool()?1:0);return 1;}
            if(V && V->Type==EJson::Number){lua_pushnumber(L,V->AsNumber());return 1;}
            if(V && V->Type==EJson::String){lua_pushstring(L,TCHAR_TO_UTF8(*V->AsString()));return 1;}
            break;
        }
        lua_pushliteral(L,"");return 1;
    }
    int UCMTextOptionValue(lua_State* L)
    {
        FString Name(UTF8_TO_TCHAR(luaL_checkstring(L, 1)));
        if (!Name.Equals(TEXT("BuffProfile-Prots"), ESearchCase::IgnoreCase) &&
            !Name.Equals(TEXT("BuffProfile-Banes"), ESearchCase::IgnoreCase)) return 0;
        size_t Length = 0;
        const char* Raw = luaL_checklstring(L, 2, &Length);
        if (!Length || Length > 7) return 0;
        for (size_t Index = 0; Index < Length; ++Index)
            if (!((Raw[Index] >= 'A' && Raw[Index] <= 'Z') || (Raw[Index] >= 'a' && Raw[Index] <= 'z'))) return 0;
        TArray<FString> Issues;
        const auto Command = ACEVTProfile::CompileCommand(TEXT("/ucm opt set ") + Name + TEXT(" ") + UTF8_TO_TCHAR(Raw), Issues);
        FString Selection;
        if (!Command || !Issues.IsEmpty() || !Command->TryGetStringField(TEXT("value"), Selection)) return 0;
        lua_pushstring(L, TCHAR_TO_UTF8(*Selection));
        return 1;
    }
    int UCMOptionValue(lua_State* L)
    {
        const char* RawName = luaL_checkstring(L, 1);
        const double Value = luaL_checknumber(L, 2);
        FString Name(UTF8_TO_TCHAR(RawName));
        if (!FMath::IsFinite(Value) || Name.IsEmpty() || Name.Len() > 128) return 0;
        for (TCHAR C : Name) if (!FChar::IsAlnum(C) && C != '-' && C != '_') return 0;
        double NumericValue = Value;
        if (Name.StartsWith(TEXT("SpellCompMin-"), ESearchCase::IgnoreCase) ||
            Name.StartsWith(TEXT("IdleCraftCount_"), ESearchCase::IgnoreCase))
        {
            // Retail converts these integer counts with Convert.ToInt32(double).
            // Test the midpoint exactly so values just above it still round up.
            if (Value < -0.5 || Value > 10000.5) return 0;
            const double Lower = FMath::FloorToDouble(Value);
            const double Fraction = Value - Lower;
            NumericValue = Lower;
            if (Fraction > 0.5 || (Fraction == 0.5 && static_cast<int32>(Lower) % 2 != 0))
                NumericValue += 1.;
        }
        const FString Prefix = TEXT("/ucm opt set ") + Name + TEXT(" ");
        for (const FString& Candidate : { FString(Value == 1 ? TEXT("true") : TEXT("false")), FString::Printf(TEXT("%.17g"), NumericValue) })
        {
            TArray<FString> Issues;
            const auto Command = ACEVTProfile::CompileCommand(Prefix + Candidate, Issues);
            if (Command && Issues.IsEmpty() && Command->GetStringField(TEXT("op")) == TEXT("option"))
            {
                lua_pushstring(L, TCHAR_TO_UTF8(*Candidate));
                return 1;
            }
        }
        return 0;
    }
    int ProjectileClear(lua_State* L)
    {
        const auto* Reader=ACEPluginLandscape::Reader;
        const auto Target=luaL_checkinteger(L,1);const auto Kind=luaL_checkinteger(L,2);const auto Height=luaL_checkinteger(L,3);
        const double Radius=luaL_checknumber(L,4),Step=luaL_checknumber(L,5);
        const bool Valid=Target>0&&Target<=MAX_uint32&&Kind>=1&&Kind<=3&&Height>=1&&Height<=3
            &&FMath::IsFinite(Radius)&&Radius>=0&&FMath::IsFinite(Step)&&Step>0;
        lua_pushboolean(L,Valid&&(!Reader||!Reader->ProjectileClear||Reader->ProjectileClear(uint32(Target),int32(Kind),int32(Height),Radius,Step)));
        return 1;
    }
    // Runs the query and pushes its JSON result. Returns false with Problem filled on failure. Kept out of
    // MetaLandscape so the frame that raises the Lua error (a longjmp) holds no C++ objects: with the two mixed,
    // MSVC aborts while unwinding (seen in ACE.Plugins.VirindiRuntime), as with classiclootrule in 05c10e7c8.
    FORCENOINLINE bool RunLandscapeQuery(lua_State* L,const char* Op,double Key,const char* Pattern,bool Names,bool CastLookup,char (&Problem)[160])
    {
        bool Failed=false;
        {
            TSharedPtr<FJsonObject> Result;FString Error;
            bool Ok;
            if(Names)
            {
                const double Start=FPlatformTime::Seconds();
                Ok=ACEPluginLandscape::QueryNames(UTF8_TO_TCHAR(Pattern),Start+.02-RegexWork,Result,Error);
                RegexWork+=FPlatformTime::Seconds()-Start;
                if(Ok && RegexWork>.02){Ok=false;Error=TEXT("Landscape regex exceeded per-tick work limit");}
            }
            else if(CastLookup)Ok=ACEPluginLandscape::QueryCast(UTF8_TO_TCHAR(Op),UTF8_TO_TCHAR(Pattern),Key!=0,Result,Error);
            else Ok=ACEPluginLandscape::Query(UTF8_TO_TCHAR(Op),uint32(Key),Result,Error);
            if(!Ok)
            {FCStringAnsi::Strncpy(Problem,TCHAR_TO_UTF8(*Error),UE_ARRAY_COUNT(Problem));Failed=true;}
            else
            {
                lua_pushcfunction(L,PushArgument);lua_pushlightuserdata(L,Result.Get());
                if(lua_pcall(L,1,1,0)!=LUA_OK){FCStringAnsi::Strncpy(Problem,"Could not marshal landscape query",UE_ARRAY_COUNT(Problem));Failed=true;}
            }
        }
        return !Failed;
    }
    int MetaLandscape(lua_State* L)
    {
        const char* Op=luaL_checkstring(L,1);const double Key=luaL_checknumber(L,2);
        if(!FMath::IsFinite(Key)||Key<0||Key>MAX_uint32||FMath::FloorToDouble(Key)!=Key)return luaL_error(L,"Invalid landscape query key");
        const bool Names=FCStringAnsi::Strcmp(Op,"names")==0;
        size_t PatternBytes=0;
        const bool CastLookup=FCStringAnsi::Strcmp(Op,"cast_target")==0||FCStringAnsi::Strcmp(Op,"cast_spell")==0;
        const char* Pattern=(Names||CastLookup)?luaL_checklstring(L,3,&PatternBytes):nullptr;
        if(CastLookup&&(PatternBytes>1024||Key>1))return luaL_error(L,"Invalid cast lookup");
        if(Names && (PatternBytes>8192 || RegexWork>=.02))return luaL_error(L,"Landscape regex exceeds input or work limit");
        // Push returned JSON inside pcall so a Lua allocation failure cannot skip C++ destructors.
        char Problem[160]={};
        if(!RunLandscapeQuery(L,Op,Key,Pattern,Names,CastLookup,Problem))return luaL_error(L,"%s",Problem);
        return 1;
    }
    int QuestLookup(lua_State* L)
    {
        const FString Op=UTF8_TO_TCHAR(luaL_checkstring(L,1));
        if(Op!=TEXT("isrefreshingquests") && lua_type(L,2)!=LUA_TSTRING)return luaL_error(L,"Expected a quest flag name");
        const FString Key=lua_type(L,2)==LUA_TSTRING ? UTF8_TO_TCHAR(lua_tostring(L,2)) : TEXT("");
        double Result=0;
        if(!ACEPluginQuests::Query(Op,Key,luaL_checknumber(L,3),Result))return luaL_error(L,"Quest tracker unavailable");
        lua_pushnumber(L,Result);return 1;
    }
    int UCMGlobal(lua_State* L);
    int Open(lua_State* L)
    {
        luaL_requiref(L, "_G", luaopen_base, 1); lua_pop(L, 1);
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatSpellName, 1);
        lua_setglobal(L, "datspellname");
        lua_pushcfunction(L,ProjectileClear);lua_setglobal(L,"projectileclear");
        lua_pushcfunction(L, MetaLandscape);lua_setglobal(L,"metalandscape");
        lua_pushcfunction(L,UCMGlobal);lua_setglobal(L,"ucmglobal");
        lua_pushcfunction(L, QuestLookup);lua_setglobal(L,"questlookup");
        lua_pushcfunction(L,UCMReadOption);lua_setglobal(L,"ucmreadoption");
        lua_pushcfunction(L, UCMTextOptionValue); lua_setglobal(L, "ucmtextoptionvalue");
        lua_pushcfunction(L, UCMOptionValue); lua_setglobal(L, "ucmoptionvalue");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatSpellScarabs, 1);lua_setglobal(L,"datspellscarabs");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatComparableSpells, 1);lua_setglobal(L,"datcomparablespells");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatSpellData, 1);
        lua_setglobal(L, "datspelldata");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatComponent<false>, 1);
        lua_setglobal(L, "datcomponentname");
        lua_pushvalue(L, 1);
        lua_pushcclosure(L, DatComponent<true>, 1);
        lua_setglobal(L, "datcomponentdata");
        luaL_requiref(L, "table", luaopen_table, 1); lua_pop(L, 1);
        luaL_requiref(L, "string", luaopen_string, 1); lua_pop(L, 1);
        luaL_requiref(L, "math", luaopen_math, 1); lua_pop(L, 1);
        luaL_requiref(L, "utf8", luaopen_utf8, 1); lua_pop(L, 1);
        // pcall/xpcall/coroutines could catch a quota exception and continue forever.
        for (const char* Key : {"dofile", "loadfile", "load", "collectgarbage", "print", "pcall", "xpcall", "getmetatable", "setmetatable"})
        { lua_pushnil(L); lua_setglobal(L, Key); }
        // Pattern matching can consume unbounded time entirely inside C, outside
        // the instruction hook. Keep the string library's bounded basic operations.
        lua_getglobal(L, "string");
        for (const char* Key : {"find", "match", "gmatch", "gsub", "dump"})
        { lua_pushnil(L); lua_setfield(L, -2, Key); }
        lua_pushcfunction(L,PlainContains);lua_setfield(L,-2,"contains");
        lua_pushcfunction(L,PlainFind);lua_setfield(L,-2,"findplain");
        lua_pop(L, 1);
        lua_pushcfunction(L,RegexMatch);lua_setglobal(L,"regexmatch");
        lua_pushcfunction(L,TryRegexMatchText);lua_setglobal(L,"tryregexmatchtext");
        lua_pushcfunction(L,RegexTest);lua_setglobal(L,"regextest");
        lua_pushcfunction(L,TryRegexTest);lua_setglobal(L,"tryregextest");
        lua_pushcfunction(L,CompileCommand);lua_setglobal(L,"vtcommand"); // Legacy plugin API alias.
        lua_pushcfunction(L,CompileCommand);lua_setglobal(L,"ucmcommand");
        lua_pushcfunction(L,SpellIndex);lua_setglobal(L,"spellindex");
        lua_pushcfunction(L,WorkAvailable);lua_setglobal(L,"workavailable");
        return 0;
    }
    int PushArgument(lua_State* L)
    { PushObject(L, static_cast<const FJsonObject*>(lua_touserdata(L, 1)), 0); return 1; }

    // Only explicit extension fields accept structured output. No metatables,
    // functions, sparse/mixed arrays, cycles or unbounded native traversal.
    TSharedPtr<FJsonValue> ReadOutput(lua_State* L,int Index,int Depth,int& Nodes,int& Bytes,FString& Error,bool ProfileData=false,bool Opaque=false)
    {
        if(Depth>12||++Nodes>(ProfileData?32768:4096)){Error=TEXT("Structured output exceeds depth/node limit");return nullptr;}
        Index=lua_absindex(L,Index);
        switch(lua_type(L,Index))
        {
        case LUA_TBOOLEAN:return MakeShared<FJsonValueBoolean>(lua_toboolean(L,Index)!=0);
        case LUA_TNUMBER:
            if(FMath::IsFinite(lua_tonumber(L,Index)))return MakeShared<FJsonValueNumber>(lua_tonumber(L,Index));
            break;
        case LUA_TSTRING:
        {
            size_t Len=0;const char* Value=lua_tolstring(L,Index,&Len);Bytes+=int(Len);
            if(Len>4096||Bytes>(ProfileData?262144:65536)){Error=TEXT("Structured output text exceeds limit");return nullptr;}
            return MakeShared<FJsonValueString>(UTF8_TO_TCHAR(Value));
        }
        case LUA_TTABLE:
        {
            const size_t Length=lua_rawlen(L,Index);if(Length>(ProfileData?2048u:1024u)){Error=TEXT("Structured array exceeds limit");return nullptr;}
            auto Object=MakeShared<FJsonObject>();TArray<TSharedPtr<FJsonValue>> Array;
            if(Length)Array.SetNum(int32(Length));
            lua_pushnil(L);
            while(lua_next(L,Index))
            {
                FString Key;int ArrayIndex=-1;
                if(Length&&lua_isinteger(L,-2)&&lua_tointeger(L,-2)>=1&&lua_tointeger(L,-2)<=int64(Length))ArrayIndex=int(lua_tointeger(L,-2))-1;
                else if(!Length&&lua_type(L,-2)==LUA_TSTRING)
                {size_t Len=0;const char* K=lua_tolstring(L,-2,&Len);Bytes+=int(Len);if(Len>128||Bytes>(ProfileData?262144:65536)){Error=TEXT("Structured key/text exceeds limit");return nullptr;}Key=UTF8_TO_TCHAR(K);}
                else {Error=TEXT("Structured tables must be objects or dense arrays");return nullptr;}
                auto Value=ReadOutput(L,-1,Depth+1,Nodes,Bytes,Error,ProfileData,Opaque);if(!Value)return nullptr;
                // Empty Lua arrays are ambiguous. Normalize documented collection keys.
                static const TSet<FString> Collections={TEXT("children"),TEXT("options"),TEXT("route"),TEXT("loot_rules"),TEXT("monsters"),TEXT("states"),TEXT("buffs"),TEXT("weapons"),TEXT("weapon_items"),TEXT("consumables"),TEXT("vendor_rules"),TEXT("buff_commands"),TEXT("conditions"),TEXT("excluded_buffs"),TEXT("excluded_buff_spells"),TEXT("restock"),TEXT("profile_rules"),TEXT("chest_rules"),TEXT("mule1_rules"),TEXT("mule2_rules"),TEXT("assist_items"),TEXT("buff_items"),TEXT("item_buff_targets"),TEXT("recharge_handlers"),TEXT("pea_recipes"),TEXT("transitions"),TEXT("rules"),TEXT("requirements"),TEXT("extras")};
                if(Value->Type==EJson::Object&&Value->AsObject()->Values.IsEmpty()
                    &&!Opaque&&Collections.Contains(Key))
                    Value=MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{});
                if(ArrayIndex>=0)Array[ArrayIndex]=Value;else Object->SetField(Key,Value);
                lua_pop(L,1);
            }
            if(Length){for(const auto& Value:Array)if(!Value){Error=TEXT("Sparse output array");return nullptr;}return MakeShared<FJsonValueArray>(Array);}
            return MakeShared<FJsonValueObject>(Object);
        }
        }
        Error=TEXT("Unsupported structured output value");return nullptr;
    }
    int UCMGlobal(lua_State* L)
    {
        const char* Operation=luaL_checkstring(L,1);const char* KeyText=luaL_checkstring(L,2);
        auto* Context=ACEPluginGlobals::PolicyContext;
        if(!Context||++Context->Calls>64){lua_pushnil(L);lua_pushliteral(L,"Global variables unavailable or per-tick limit reached");return 2;}
        const FString Op=UTF8_TO_TCHAR(Operation),Key=UTF8_TO_TCHAR(KeyText);
        auto Input=MakeShared<FJsonObject>();auto Reply=MakeShared<FJsonObject>();FString Error;
        Input->SetStringField(TEXT("operation"),Op);Input->SetStringField(TEXT("name"),Key);
        if(Op==TEXT("set"))
        {
            if(lua_type(L,4)==LUA_TSTRING)Input->SetStringField(TEXT("expected_token"),UTF8_TO_TCHAR(lua_tostring(L,4)));
            int Nodes=0,Bytes=0;auto Value=ReadOutput(L,3,0,Nodes,Bytes,Error,true);
            if(Value)Input->SetField(TEXT("value"),Value);
        }
        if(Context->Provider.IsEmpty())Error=TEXT("No plugin provides global variables");
        if(Error.IsEmpty()&&ACEPluginGlobals::Request(Context->Directory,Context->Provider,Context->Server,Input,Reply,Error,&Key))
        {
            lua_pushcfunction(L,PushArgument);lua_pushlightuserdata(L,&Reply.Get());
            if(lua_pcall(L,1,1,0)==LUA_OK)return 1;
            lua_pop(L,1);Error=TEXT("Global variable exceeds VM input limits");
        }
        lua_pushnil(L);lua_pushstring(L,TCHAR_TO_UTF8(*Error));return 2;
    }
}

FACEPluginVM::FACEPluginVM(UACEDatSubsystem* InDat) : Dat(InDat)
{
    State = lua_newstate([](void* Ud, void* Ptr, size_t Old, size_t New) -> void*
    {
        auto* Self = static_cast<FACEPluginVM*>(Ud);
        if (!Ptr) Old = 0; // Lua uses osize as a type tag for new allocations.
        if (!New) { FMemory::Free(Ptr); Self->Bytes -= Old; return nullptr; }
        if (New > MemoryLimit || Self->Bytes - Old > MemoryLimit - New) return nullptr;
        void* Result = FMemory::Realloc(Ptr, New);
        if (Result) {Self->Bytes = Self->Bytes - Old + New;Self->PeakBytes=FMath::Max(Self->PeakBytes,Self->Bytes);}
        return Result;
    }, this);
}
bool FACEPluginVM::PrepareClassicLoot(const FString& Folder,FJsonObject& TickProfile,FString& Error)
{
    FString Filename;
    if(!TickProfile.TryGetStringField(TEXT("loot_classic_filename"),Filename) || Filename.IsEmpty())
    {
        if(ClassicActivation) SetClassicLootIndex(FString(),nullptr);
        return true;
    }
    if(!ClassicActivation || ClassicFilename!=Filename || ClassicFolder!=Folder)
    {
        auto Fields=MakeShared<FJsonObject>();
        if(!ActivateClassicLoot(Folder,Filename,*Fields,Error)) return false;
        ClassicActivation=MoveTemp(Fields);
        ClassicFilename=Filename;
        ClassicFolder=Folder;
    }
    TickProfile.RemoveField(TEXT("loot_rules"));
    TickProfile.RemoveField(TEXT("salvage_policy"));
    for(const auto& Pair:ClassicActivation->Values) TickProfile.SetField(Pair.Key,Pair.Value);
    return true;
}
bool FACEPluginVM::ActivateClassicLoot(const FString& ManagedFolder,const FString& Filename,FJsonObject& Profile,FString& Error)
{
    if(ManagedFolder.IsEmpty() || Filename!=FPaths::GetCleanFilename(Filename) ||
        Filename.Contains(TEXT(":")) || !FPaths::GetExtension(Filename).Equals(TEXT("utl"),ESearchCase::IgnoreCase))
    {
        Error=TEXT("Select a Classic .utl file from the configured loot profile folder.");
        return false;
    }
    auto Loaded=ACEClassicLootStream::FRuntimeIndex::Load(ManagedFolder/Filename,Error);
    if(!Loaded || !Loaded->ValidateForRuntime(Error)) return false;
    TArray<FString> Issues;
    if(!Loaded->ApplySalvagePolicy(Profile,Issues))
    {
        Error=FString::Join(Issues,TEXT("; "));
        return false;
    }
    const FString Id=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    Profile.RemoveField(TEXT("loot_rules"));
    Profile.SetStringField(TEXT("classic_profile_id"),Id);
    Profile.SetNumberField(TEXT("classic_rule_count"),Loaded->Rules.Num());
    TArray<TSharedPtr<FJsonValue>> ObserverLabels;
    for(int32 N=0;N<FMath::Min(400,Loaded->Rules.Num());++N)
        ObserverLabels.Add(MakeShared<FJsonValueString>(Loaded->Rules[N].Label));
    Profile.SetArrayField(TEXT("classic_observer_labels"),ObserverLabels);
    Profile.SetBoolField(TEXT("classic_has_salvage"),Loaded->HasEnabledSalvage);
    SetClassicLootIndex(Id,MakeShareable(Loaded.Release()));
    return true;
}
void FACEPluginVM::SetClassicLootIndex(const FString& Id,TSharedPtr<const ACEClassicLootStream::FRuntimeIndex> Index)
{
    ClassicActivation.Reset();
    ClassicFilename.Reset();
    ClassicFolder.Reset();
    ClassicProfileId=Id;
    ClassicIndex=MoveTemp(Index);
    ClassicRule.Reset();
    ClassicOrdinal=INDEX_NONE;
}
const char* FACEPluginVM::ResolveClassicLootRule(lua_State* L,const char* Id,lua_Integer Row)
{
    if(!ClassicIndex || ClassicProfileId!=UTF8_TO_TCHAR(Id) || Row<1 || Row>ClassicIndex->Rules.Num())
        return "Unknown Classic loot profile or rule";
    const int32 Ordinal=int32(Row-1);
    if(ClassicOrdinal!=Ordinal)
    {
        TArray<FString> Issues;
        ClassicRule=ClassicIndex->ConvertRule(Ordinal,Issues);
        ClassicOrdinal=Ordinal;
    }
    if(!ClassicRule) return "Classic loot rule could not be converted";
    PushObject(L,ClassicRule.Get(),0);
    return nullptr;
}
int FACEPluginVM::PushClassicLootRule(lua_State* L)
{
    // Lua errors longjmp. Raise them only from this frame, which holds no C++
    // objects; the FString/TArray work lives in ResolveClassicLootRule. With the
    // two mixed, MSVC could abort while unwinding (seen in ClassicLootStream).
    auto* VM=static_cast<FACEPluginVM*>(lua_touserdata(L,lua_upvalueindex(1)));
    const char* Id=luaL_checkstring(L,1);
    const lua_Integer Row=luaL_checkinteger(L,2);
    const char* Failure=VM->ResolveClassicLootRule(L,Id,Row);
    if(Failure) return luaL_error(L,"%s",Failure);
    return 1;
}
FACEPluginVM::~FACEPluginVM() { if (State) lua_close(State); }
bool FACEPluginVM::Load(const FString& Source, FString& Error, const FString& Policy, int32 SourceLimit)
{
    SpellIndexWork=0;Instructions=0;RegexWork=0;
    if (!State) { Error = TEXT("Cannot initialize plugin VM"); return false; }
    FTCHARToUTF8 Utf8(*Source, Source.Len());
    // Native fixtures and the idle-mana path can load the shipped policy directly.
    // Only the exact bundled source receives the larger allowance in that case.
    if(SourceLimit==StandardSourceLimit && Utf8.Length()>SourceLimit && Utf8.Length()<=CompanionSourceLimit)
    {
        const auto BuiltIn=IPluginManager::Get().FindPlugin(TEXT("ACEClient"));
        FString Shipped;
        if(BuiltIn && FFileHelper::LoadFileToString(Shipped,*(BuiltIn->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")))
            && Source.Equals(Shipped,ESearchCase::CaseSensitive))SourceLimit=CompanionSourceLimit;
    }
    if (Utf8.Length() > SourceLimit)
    {
        Error = FString::Printf(TEXT("main.lua exceeds %d KiB"), SourceLimit / 1024);
        return false;
    }
    lua_pushcfunction(State, Open);
    lua_pushlightuserdata(State, &Dat);
    if (lua_pcall(State, 1, 0, 0) != LUA_OK) { Error = LuaError(State); return false; }
    lua_sethook(State, Budget, LUA_MASKCOUNT, 1000);
    lua_pushlightuserdata(State,this);
    lua_pushcclosure(State,PushClassicLootRule,1);
    lua_setglobal(State,"classiclootrule");
    // One bounded rule evaluator is shared by UCM and Item Tools. Scripts still
    // have no filesystem access; this is an engine-supplied API module.
    FString Rules;
    const auto Plugin=IPluginManager::Get().FindPlugin(TEXT("ACEClient"));
    if(!Plugin||!FFileHelper::LoadFileToString(Rules,*(Plugin->GetBaseDir()/TEXT("ClientMods/loot_rules.lua")))||Rules.Len()>65536)
    {Error=TEXT("Shared loot evaluator is missing or invalid");return false;}
    FTCHARToUTF8 RuleUtf8(*Rules);
    if(luaL_loadbufferx(State,RuleUtf8.Get(),RuleUtf8.Length(),"loot_rules","t")!=LUA_OK||lua_pcall(State,0,1,0)!=LUA_OK)
    {Error=LuaError(State);lua_settop(State,0);return false;}
    lua_setglobal(State,"lootmatch");
    if(!Policy.IsEmpty())
    {
        if(Policy!=TEXT("ucm")&&Policy!=TEXT("itemtools")){Error=TEXT("Unknown built-in policy module");return false;}
        FString PolicySource;
        if(!FFileHelper::LoadFileToString(PolicySource,*(Plugin->GetBaseDir()/TEXT("ClientMods")/Policy/TEXT("main.lua")))){Error=TEXT("Policy module unavailable");return false;}
        FTCHARToUTF8 PolicyUTF8(*PolicySource);
        if(luaL_loadbufferx(State,PolicyUTF8.Get(),PolicyUTF8.Length(),"builtinpolicy","t")!=LUA_OK||lua_pcall(State,0,1,0)!=LUA_OK||!lua_isfunction(State,-1))
        {Error=LuaError(State);lua_settop(State,0);return false;}
        lua_setglobal(State,"builtinpolicy");Instructions=0;
        FString Defaults;TSharedPtr<FJsonObject> DefaultProfile;
        if(FFileHelper::LoadFileToString(Defaults,*(Plugin->GetBaseDir()/TEXT("ClientMods")/Policy/TEXT("default.json")))&&FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Defaults),DefaultProfile))
        {
            lua_pushcfunction(State,PushArgument);lua_pushlightuserdata(State,DefaultProfile.Get());
            if(lua_pcall(State,1,1,0)!=LUA_OK){Error=LuaError(State);return false;}lua_setglobal(State,"builtinprofile");
        }
    }
    if (luaL_loadbufferx(State, Utf8.Get(), Utf8.Length(), "plugin", "t") != LUA_OK || lua_pcall(State, 0, 1, 0) != LUA_OK)
    { Error = LuaError(State); lua_settop(State, 0); return false; }
    if (!lua_isfunction(State, -1)) { Error = TEXT("Plugin must return a tick(snapshot, profile) function"); return false; }
    lua_pushcfunction(State,StoreTick); lua_insert(State,-2);
    if(lua_pcall(State,1,1,0)!=LUA_OK){Error=LuaError(State);return false;}
    Function=int(lua_tointeger(State,-1));lua_pop(State,1);
    return true;
}
void FACEPluginVM::PushInventory(lua_State* L,const TArray<TSharedPtr<FJsonValue>>& Rows)
{
    lua_createtable(L,Rows.Num(),0);
    const int NewTable=lua_gettop(L);
    if(InventoryTable.Ref!=LUA_NOREF)
    {
        // Keep the old outer table intact for in-flight decisions. Carry forward
        // only immutable rows that still occupy the same slot in the new snapshot.
        lua_rawgeti(L,LUA_REGISTRYINDEX,InventoryTable.Ref);
        for(int32 I=0;I<FMath::Min(Rows.Num(),InventoryRows.Num());++I)
            if(Rows[I] && InventoryRows[I].Pin()==Rows[I])
            {
                lua_rawgeti(L,-1,I+1);
                lua_rawseti(L,NewTable,I+1);
            }
        lua_pop(L,1);
        luaL_unref(L,LUA_REGISTRYINDEX,InventoryTable.Ref);
        InventoryTable.Ref=LUA_NOREF;
    }
    else InventoryRows.Reset();
    InventoryRows.SetNum(Rows.Num());
    for(int32 I=0;I<Rows.Num();++I)
        if(InventoryRows[I].Pin()!=Rows[I])
        {
            PushJson(L,Rows[I].Get(),2);
            lua_rawseti(L,NewTable,I+1);
            InventoryRows[I]=Rows[I];
        }
}

int FACEPluginVM::PushUCMArgument(lua_State* L)
{
    const auto* Object=static_cast<const FJsonObject*>(lua_touserdata(L,1));
    auto* VM=static_cast<FACEPluginVM*>(lua_touserdata(L,2));
    const bool Profile=lua_toboolean(L,3)!=0;
    // Release obsolete references before marshalling replacements against the VM heap limit.
    auto Invalidate=[&](FInputTable& Table,const TCHAR* Field)
    {
        const auto* Current=Object->Values.Find(Field);
        if(Table.Ref!=LUA_NOREF && (!Current || !Current->IsValid() || Table.Source.Pin()!=*Current))
        {
            luaL_unref(L,LUA_REGISTRYINDEX,Table.Ref);
            Table.Ref=LUA_NOREF;
            Table.Source.Reset();
        }
    };
    if(Profile)Invalidate(VM->LootRulesTable,TEXT("loot_rules"));
    else
    {
        Invalidate(VM->SpellTable,TEXT("spells"));
        Invalidate(VM->KnownSpellTable,TEXT("known_spells"));
        if(!Object->HasTypedField<EJson::Array>(TEXT("inventory")))
        {
            Invalidate(VM->InventoryTable,TEXT("inventory"));
            VM->InventoryRows.Reset();
        }
    }
    lua_createtable(L,0,Object->Values.Num());
    for(const auto& Field:Object->Values)
    {
        FInputTable* Table=nullptr;
        if(Profile && Field.Key==TEXT("loot_rules"))Table=&VM->LootRulesTable;
        else if(!Profile && Field.Key==TEXT("spells"))Table=&VM->SpellTable;
        else if(!Profile && Field.Key==TEXT("known_spells"))Table=&VM->KnownSpellTable;
        else if(!Profile && Field.Key==TEXT("inventory"))Table=&VM->InventoryTable;
        if(Table && Table->Ref!=LUA_NOREF && Table->Source.Pin()==Field.Value)lua_rawgeti(L,LUA_REGISTRYINDEX,Table->Ref);
        else
        {
            if(Table==&VM->InventoryTable && Field.Value && Field.Value->Type==EJson::Array)
                VM->PushInventory(L,Field.Value->AsArray());
            else PushJson(L,Field.Value.Get(),1);
            if(Table && Field.Value && Field.Value->Type==EJson::Array)
            {
                lua_pushvalue(L,-1);
                Table->Ref=luaL_ref(L,LUA_REGISTRYINDEX);
                Table->Source=Field.Value;
            }
        }
        lua_setfield(L,-2,TCHAR_TO_UTF8(*Field.Key));
    }
    // Lazy fields: reading one of them from the snapshot during this step builds it once (metatable __index).
    if(!Profile && !VM->LazyFields.IsEmpty() && VM->LazyResolver)
    {
        lua_createtable(L,0,1);
        lua_pushlightuserdata(L,VM);
        lua_pushinteger(L,lua_Integer(VM->LazyGeneration));
        lua_pushcclosure(L,ResolveLazyField,2);
        lua_setfield(L,-2,"__index");
        lua_setmetatable(L,-2);
    }
    return 1;
}

int FACEPluginVM::ResolveLazyField(lua_State* L)
{
    auto* VM=static_cast<FACEPluginVM*>(lua_touserdata(L,lua_upvalueindex(1)));
    if(!VM || lua_tointeger(L,lua_upvalueindex(2))!=lua_Integer(VM->LazyGeneration) || !VM->LazyResolver || lua_type(L,2)!=LUA_TSTRING)
    {lua_pushnil(L);return 1;}
    const FString Key=UTF8_TO_TCHAR(lua_tostring(L,2));
    if(!VM->LazyFields.Contains(Key)){lua_pushnil(L);return 1;}
    TSharedPtr<FJsonValue> Value=VM->LazyResolver(Key);
    if(!Value||Value->IsNull()){lua_pushnil(L);return 1;}
    PushJson(L,Value.Get(),1);
    lua_pushvalue(L,2);lua_pushvalue(L,-2);lua_rawset(L,1); // cache on the snapshot table for the rest of the step
    return 1;
}

bool FACEPluginVM::Step(const TSharedPtr<FJsonObject>& Snapshot, const TSharedPtr<FJsonObject>& Profile,
    TSharedPtr<FJsonObject>& Intent, FString& Error, bool bBundledUCMInputs)
{
    ACE_PROFILE_SCOPE(PluginLua);
    TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginLuaStep);
    Intent.Reset();RegexWork=0;SpellIndexWork=0;Instructions=0;
    lua_settop(State, 0);
    LastStepCosts={};double PhaseStart=FPlatformTime::Seconds();double* Phase=&LastStepCosts.Inputs;
    auto NextPhase=[&](double* Next){const double Now=FPlatformTime::Seconds();*Phase+=Now-PhaseStart;PhaseStart=Now;Phase=Next;};
    ON_SCOPE_EXIT { NextPhase(Phase); lua_settop(State, 0); ++LazyGeneration; LazyFields.Reset(); LazyResolver = nullptr; };
    if(!bBundledUCMInputs){ LazyFields.Reset(); LazyResolver = nullptr; }
    lua_sethook(State, Budget, LUA_MASKCOUNT, 1000);
    lua_rawgeti(State, LUA_REGISTRYINDEX, Function);
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginLuaInputs);
        for(bool IsProfile:{false,true})
        {
            auto* Object=IsProfile?Profile.Get():Snapshot.Get();
            const bool Reuse=bBundledUCMInputs && Object;
            lua_pushcfunction(State,Reuse?PushUCMArgument:PushArgument);
            lua_pushlightuserdata(State,Object);
            if(Reuse){lua_pushlightuserdata(State,this);lua_pushboolean(State,IsProfile);}
            const int Result=lua_pcall(State,Reuse?3:1,1,0);
            if(Result!=LUA_OK){Error=RuntimeError(IsProfile?TEXT("profile input"):TEXT("snapshot input"),Result,Snapshot.Get(),Profile.Get());return false;}
        }
    }
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginLuaCallback);
        NextPhase(&LastStepCosts.Callback);
        const int Result=lua_pcall(State,2,1,0);
        if(Result!=LUA_OK){Error=RuntimeError(TEXT("callback"),Result,Snapshot.Get(),Profile.Get());return false;}
    }
    NextPhase(&LastStepCosts.Output);
    if (lua_isnil(State, -1)) return true;
    if (!lua_istable(State, -1)) { Error = TEXT("Tick must return nil or an intent table"); return false; }
    Intent = MakeShared<FJsonObject>();
    lua_pushnil(State);
    int Count = 0;
    while (lua_next(State, -2))
    {
        if (++Count > 32 || lua_type(State, -2) != LUA_TSTRING) { Error = TEXT("Invalid intent fields"); return false; }
        size_t KeyLength = 0; const char* KeyText = lua_tolstring(State, -2, &KeyLength);
        if (KeyLength > 128) { Error = TEXT("Intent key exceeds limit"); return false; }
        const FString Key = UTF8_TO_TCHAR(KeyText);
        if (lua_type(State, -1) == LUA_TSTRING)
        {
            size_t Len = 0; const char* Value = lua_tolstring(State, -1, &Len);
            if (Len > 1024) { Error = TEXT("Intent text exceeds limit"); return false; }
            Intent->SetStringField(Key, UTF8_TO_TCHAR(Value));
        }
        else if (lua_type(State, -1) == LUA_TNUMBER)
        {
            const double Value = lua_tonumber(State, -1);
            if (!FMath::IsFinite(Value)) { Error = TEXT("Non-finite intent value"); return false; }
            Intent->SetNumberField(Key, Value);
        }
        else if (lua_isboolean(State, -1)) Intent->SetBoolField(Key, lua_toboolean(State, -1) != 0);
        else if(Key==TEXT("services_profile")&&lua_istable(State,-1))
        {
            // The native UCM executor uses the effective settings after meta
            // overrides. Apply the same bounded decoder used for profile data.
            int Nodes=0,OutputBytes=0;
            auto Value=ReadOutput(State,-1,0,Nodes,OutputBytes,Error,true);
            if(!Value)return false;
            if(Value->Type!=EJson::Object){Error=TEXT("Invalid services profile");return false;}
            Intent->SetField(Key,Value);
        }
        else if((Key==TEXT("gear_observations")||Key==TEXT("meta_echoes")||Key==TEXT("ucm_pvar_rows")||Key==TEXT("global_variables")||Key==TEXT("ucm_options")||Key==TEXT("windows")||Key==TEXT("quest_tracker")||Key==TEXT("meta_views")||Key==TEXT("route_style")||Key==TEXT("presentation")||Key==TEXT("state")||Key==TEXT("ui")||Key==TEXT("chat_aliases")||Key==TEXT("chat_filters")||Key==TEXT("chat_subscriptions")||Key==TEXT("markers")||Key==TEXT("world_plates")||Key==TEXT("terrain_overlay")||Key==TEXT("messages")||Key==TEXT("client_channels")||Key==TEXT("client_messages")||Key==TEXT("requests")||Key==TEXT("profile_patch"))&&lua_istable(State,-1))
        {
            // windows nests each ui two levels deeper ([i].ui), so it starts two levels up to give a window ui's depth.
            int Nodes=0,OutputBytes=0;auto Value=ReadOutput(State,-1,Key==TEXT("windows")?-2:0,Nodes,OutputBytes,Error,Key==TEXT("quest_tracker")||Key==TEXT("profile_patch")||Key==TEXT("requests")||Key==TEXT("meta_views")||Key==TEXT("global_variables")||Key==TEXT("windows"),Key==TEXT("client_messages"));
            if(!Value){lua_settop(State,0);return false;}
            // Lua's empty table has no array/object distinction.
            if(Key!=TEXT("route_style")&&Key!=TEXT("terrain_overlay")&&Key!=TEXT("global_variables")&&Key!=TEXT("ucm_options")&&Key!=TEXT("presentation")&&Key!=TEXT("state")&&Key!=TEXT("profile_patch")&&Value->Type==EJson::Object&&Value->AsObject()->Values.IsEmpty())Value=MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{});
            if(Key==TEXT("meta_views") && Value->Type==EJson::Array)
            {
                for(const auto& Entry:Value->AsArray())if(Entry->Type==EJson::Object)
                {
                    const auto View=Entry->AsObject();
                    const TSharedPtr<FJsonObject>* Empty=nullptr;
                    if(View->TryGetObjectField(TEXT("controls"),Empty)&&(*Empty)->Values.IsEmpty())
                        View->SetArrayField(TEXT("controls"),{});
                }
            }
            Intent->SetField(Key,Value);
        }
        else if(Key==TEXT("runtime_route")&&lua_istable(State,-1))
        {
            // Narrow overlay output: no arbitrary nested Lua objects or cycles.
            const size_t Num=lua_rawlen(State,-1);if(Num>2048){Error=TEXT("Overlay route exceeds 2048 points");return false;}
            TArray<TSharedPtr<FJsonValue>> Route;
            for(size_t I=1;I<=Num;++I)
            {
                lua_rawgeti(State,-1,I);if(!lua_istable(State,-1)){Error=TEXT("Invalid overlay waypoint");return false;}
                auto Point=MakeShared<FJsonObject>();
                for(const char* Field:{"cell","x","y","z"})
                {
                    lua_getfield(State,-1,Field);
                    if(lua_type(State,-1)!=LUA_TNUMBER||!FMath::IsFinite(lua_tonumber(State,-1))){Error=TEXT("Invalid overlay coordinate");return false;}
                    Point->SetNumberField(UTF8_TO_TCHAR(Field),lua_tonumber(State,-1));lua_pop(State,1);
                }
                lua_getfield(State,-1,"kind");size_t Len=0;const char* Kind=lua_tolstring(State,-1,&Len);
                if(Kind&&Len<=32)Point->SetStringField(TEXT("kind"),UTF8_TO_TCHAR(Kind));lua_pop(State,1);
                for(const char* Field:{"legacy","walk_first"})
                {
                    lua_getfield(State,-1,Field);
                    if(lua_isboolean(State,-1))Point->SetBoolField(UTF8_TO_TCHAR(Field),lua_toboolean(State,-1)!=0);
                    lua_pop(State,1);
                }
                Route.Add(MakeShared<FJsonValueObject>(Point));lua_pop(State,1);
            }
            Intent->SetArrayField(Key,Route);
        }
        lua_pop(State, 1);
    }
    lua_settop(State, 0);
    return true;
}

FString FACEPluginVM::RuntimeError(const TCHAR* Phase,int Result,const FJsonObject* Snapshot,const FJsonObject* Profile) const
{
    if(Result!=LUA_ERRMEM)return LuaError(State);
    auto Count=[](const FJsonObject* Object,const TCHAR* Key)
    {const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;return Object&&Object->TryGetArrayField(Key,Values)?Values->Num():0;};
    return FString::Printf(TEXT("Lua memory limit reached during %s (heap %.2f/%.0f MiB, peak %.2f MiB; inventory %d, spells %d, targets %d, contents %d, loot rules %d)"),
        Phase,Bytes/1048576.,MemoryLimit/1048576.,PeakBytes/1048576.,Count(Snapshot,TEXT("inventory")),Count(Snapshot,TEXT("spells")),
        Count(Snapshot,TEXT("targets")),Count(Snapshot,TEXT("contents")),Count(Profile,TEXT("loot_rules")));
}
