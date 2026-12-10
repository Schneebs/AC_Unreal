#include "ACEPluginLSD.h"
#include "Mods/ACEPluginHitchLog.h"
#include "ACEVTObjectClass.h"
#include "ACEPluginVTOptions.h"
#include "ACEPluginQuests.h"
#include "Mods/ACEPluginGlobals.h"
#include "Mods/ACEPluginSubsystem.h"
#include "ACEInventoryRules.h"
#include "ACEVendorPricing.h"
#include "ACEPluginChatAliases.h"
#include "ACEPluginTradeAcceptance.h"
#include "Mods/ACEPluginColor.h"
#include "Mods/ACEPluginCatalog.h"
#include "HAL/PlatformFileManager.h"
#include "ACEDatSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACEPluginEnchantments.h"
#include "ACEPlayerController.h"
#include "UI/ACEUIGameplayBinder.h"
#include "IPAddress.h"
#include "ACESession.h"
#include "GameFramework/Pawn.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "ACETranslateRoute.h"
#include "ACEPluginFilePublish.h"
#include "ACEVTProfile.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/SecureHash.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace
{
namespace ACEPluginPublicAPIPrivate
{
    // Explicit local S/N declarations avoid overload collisions with the
    // automation host when Unreal combines these sources in a unity build.
    FString S(const TSharedPtr<FJsonObject>& O,const TCHAR* K,const FString& D=FString())
    {FString V;return O&&O->TryGetStringField(K,V)?V:D;}
    double N(const TSharedPtr<FJsonObject>& O,const TCHAR* K,double D=0)
    {double V;return O&&O->TryGetNumberField(K,V)&&FMath::IsFinite(V)?V:D;}
    bool B(const TSharedPtr<FJsonObject>& O,const TCHAR* K,bool D=true)
    {bool V;return O&&O->TryGetBoolField(K,V)?V:D;}
    FString Encode(const TSharedPtr<FJsonObject>& O)
    {FString R;FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&R));return R;}
    bool IsValidPluginStorageName(const FString& V)
    {if(V.IsEmpty()||V.Len()>64)return false;for(TCHAR C:V)if(!FChar::IsAlnum(C)&&C!='_'&&C!='-')return false;return true;}
    bool Read(const FString& Path,TSharedPtr<FJsonObject>& O)
    {FString T;return IFileManager::Get().FileSize(*Path)<=8*1024*1024&&FFileHelper::LoadFileToString(T,*Path)&&FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(T),O)&&O.IsValid();}
    bool Write(const FString& Path,const TSharedPtr<FJsonObject>& O)
    {const FString T=Encode(O);if(FTCHARToUTF8(*T).Length()>8*1024*1024)return false;IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path),true);return FFileHelper::SaveStringToFile(T,*(Path+TEXT(".tmp")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)&&IFileManager::Get().Move(*Path,*(Path+TEXT(".tmp")),true,true);}
    TSharedPtr<FJsonObject> MetaPresentation(const TSharedPtr<FJsonObject>& Source, bool IsView)
    {
        auto Row=MakeShared<FJsonObject>();
        for(const TCHAR* Key:{TEXT("name"),TEXT("visible"),TEXT("width"),TEXT("height")})
            if(auto Value=Source->TryGetField(Key))Row->SetField(Key,Value);
        if(IsView)
        {
            if(auto Title=Source->TryGetField(TEXT("title")))Row->SetField(TEXT("title"),Title);
            TArray<TSharedPtr<FJsonValue>> Controls;
            const TArray<TSharedPtr<FJsonValue>>* Original=nullptr;
            if(Source->TryGetArrayField(TEXT("controls"),Original))
                for(const auto& C:*Original)
                    if(C && C->Type==EJson::Object)Controls.Add(MakeShared<FJsonValueObject>(MetaPresentation(C->AsObject(),false)));
            Row->SetArrayField(TEXT("controls"),Controls);
        }
        else for(const TCHAR* Key:{TEXT("type"),TEXT("text"),TEXT("left"),TEXT("top")})
            if(auto Value=Source->TryGetField(Key))Row->SetField(Key,Value);
        return Row;
    }
    TSharedPtr<FJsonObject> FindMetaControl(const TArray<TSharedPtr<FJsonValue>>& Views,const FString& View,const FString& Name)
    {
        for(const auto& V:Views)
        {
            if(!V || V->Type!=EJson::Object)continue;
            auto Row=V->AsObject();
            const TArray<TSharedPtr<FJsonValue>>* Controls=nullptr;
            if(!S(Row,TEXT("name")).Equals(View,ESearchCase::CaseSensitive) || !Row->TryGetArrayField(TEXT("controls"),Controls))continue;
            for(const auto& C:*Controls)
                if(C && C->Type==EJson::Object && S(C->AsObject(),TEXT("name")).Equals(Name,ESearchCase::CaseSensitive))return C->AsObject();
        }
        return nullptr;
    }
    TSharedPtr<FJsonObject> Control(const TArray<TSharedPtr<FJsonValue>>& Rows,const FString& Id)
    {
        for(const auto& V:Rows)if(V&&V->Type==EJson::Object)
        {auto R=V->AsObject();if(!B(R,TEXT("enabled")))continue;if(S(R,TEXT("id"))==Id)return R;const TArray<TSharedPtr<FJsonValue>>* Children=nullptr;if(R->TryGetArrayField(TEXT("children"),Children))if(auto Found=Control(*Children,Id))return Found;}
        return nullptr;
    }
}
} // anonymous namespace

TSharedPtr<FACEClientPlugin> UACEPluginSubsystem::PolicyPlugin() const
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    // There is one gameplay driver. Observers never change its profile context.
    for(const auto& P:Plugins)if(P->Running&&P->Enabled&&P->IsPolicy())return P;
    if(auto Idle=Find(IdleManaOwner);Idle&&Idle->Enabled&&Idle->IsPolicy())return Idle;
    return Find(TEXT("ucm")); // Preserve stopped UCM route preview/settings.
}

void UACEPluginSubsystem::QueuePluginEvent(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& E)
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    E->SetNumberField(TEXT("serial"),++PluginEventSerial);
    int32 Bytes=FTCHARToUTF8(*Encode(E)).Length();
    for(const auto& V:P.PluginEvents)Bytes+=FTCHARToUTF8(*Encode(V->AsObject())).Length();
    while(!P.PluginEvents.IsEmpty()&&(P.PluginEvents.Num()>=64||Bytes>384*1024))
    {Bytes-=FTCHARToUTF8(*Encode(P.PluginEvents[0]->AsObject())).Length();P.PluginEvents.RemoveAt(0);}
    P.PluginEvents.Add(MakeShared<FJsonValueObject>(E));P.NextDecision=0;
}

const TArray<FString>& UACEPluginSubsystem::LazySnapshotFields()
{
    // Every world object's id, read only by UtilityBelt's wobjectisvalid quest function; ~0.9 ms a step to build.
    static const TArray<FString> Fields={TEXT("physics_object_ids")};
    return Fields;
}

TSharedPtr<FJsonValue> UACEPluginSubsystem::BuildLazySnapshotField(const FACEClientPlugin& P, const FString& Field)
{
    if(!P.WantsSnapshotField(*Field)||(P.Companion&&!P.Permissions.Contains(TEXT("data"))))return nullptr;
    auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession();if(!Session)return nullptr;
    auto Values=MakeShared<FJsonObject>();
    if(Field==TEXT("physics_object_ids"))
    {
        for(const auto& Pair:Session->GetWorldObjects())
            if(Pair.Value.bHasServerPhysicsDescription && !Pair.Value.bPhysicsDescriptionPending)
                Values->SetBoolField(FString::Printf(TEXT("%u"),uint32(Pair.Key)),true);
    }
    else return nullptr;
    return MakeShared<FJsonValueObject>(Values);
}

TSharedPtr<FJsonObject> UACEPluginSubsystem::PublicSnapshot(FACEClientPlugin& P)
{
    ACE_PLUGIN_SCOPE("Public");
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    ACE_PLUGIN_MARK("Public:L117");
    auto Common=CompanionSnapshot(P);
    const bool DataAllowed=!P.Companion||P.Permissions.Contains(TEXT("data"));
    // Character-only observers should never build inventory, spell tables,
    // navigation visibility, or vendor transaction data just to discard it.
    static const TSet<FString> Lightweight={TEXT("airborne"),TEXT("waypoint_target"),TEXT("waypoint_arrow_visible"),TEXT("enlightenment_dialogs"),TEXT("xp_training"),TEXT("ucm_vt_settings"),TEXT("ucm_weapon_selection"),
        TEXT("ucm_spell_margins"),TEXT("item_click"),TEXT("item_loot"),TEXT("physics_object_ids"),TEXT("char_dids"),TEXT("char_iids"),TEXT("char_positions"),TEXT("character_enchantments"),TEXT("attributes"),
        TEXT("char_strings"),TEXT("char_ints"),TEXT("char_quads"),TEXT("char_doubles"),TEXT("char_bools"),TEXT("inventory"),TEXT("inventory_truncated"),TEXT("inventory_revision"),TEXT("appraisal_revision"),
        TEXT("window_chrome_hidden"),TEXT("level"),TEXT("character_name"),TEXT("action_serial"),TEXT("action_error"),TEXT("last_spell"),TEXT("last_spell_confirmed"),TEXT("profile_name"),TEXT("waiting_action"),
        TEXT("log"),TEXT("panel"),TEXT("activity_failure"),TEXT("capabilities"),TEXT("automation_owner"),TEXT("ucm_running"),TEXT("ucm_meta"),TEXT("ucm_meta_state"),TEXT("action_events"),TEXT("inventory_failure_serial"),
        TEXT("inventory_failure_item"),TEXT("inventory_failure_error"),TEXT("vendor_info"),TEXT("combat_kill_serial"),TEXT("character_events"),TEXT("trade"),TEXT("cast_busy"),TEXT("ucm_meta_views"),
        TEXT("ucm_route_preview"),TEXT("world_plate_limit"),TEXT("objects"),TEXT("objects_truncated"),TEXT("selection"),TEXT("tracked_targets"),TEXT("target_effects"),TEXT("client_bus"),TEXT("hunt_ledger"),
        TEXT("supply_ledger")};
    bool FullData=!P.SelectiveSnapshot;
    ACE_PLUGIN_MARK("Public:L130");
    if(P.SelectiveSnapshot)for(const auto& Field:P.SnapshotFields)if(!Common->HasField(Field)&&!Lightweight.Contains(Field)){FullData=true;break;}
    ACE_PLUGIN_MARK("Public:L131");
    auto Result=(DataAllowed&&FullData)?ItemToolsSnapshot(&P):MakeShared<FJsonObject>();
    ACE_PLUGIN_MARK("Public:L132");
    if(DataAllowed && !FullData)
    {
        auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();const auto& V=C->GetPlayerVitalsView();
        auto Qualities=[&](const TCHAR* Field,const auto& Map)
        {
            if(!P.WantsSnapshotField(Field))return;
            auto J=MakeShared<FJsonObject>();for(const auto& Pair:Map)J->SetNumberField(FString::FromInt(Pair.Key),double(Pair.Value));Result->SetObjectField(Field,J);
        };
        Qualities(TEXT("char_ints"),V.StatQualityInts);Qualities(TEXT("char_quads"),V.QualityInt64s);
        Qualities(TEXT("char_doubles"),V.QualityDoubles);Qualities(TEXT("char_bools"),V.QualityBools);
        if(P.WantsSnapshotField(TEXT("char_strings")))
        {
            auto J=MakeShared<FJsonObject>();for(const auto& Pair:V.QualityStrings)J->SetStringField(FString::FromInt(Pair.Key),Pair.Value);
            if(!J->HasField(TEXT("1"))&&C->GetSession())J->SetStringField(TEXT("1"),C->GetSession()->GetPlayerName());Result->SetObjectField(TEXT("char_strings"),J);
        }
        if(P.WantsSnapshotField(TEXT("inventory"))||P.WantsSnapshotField(TEXT("inventory_truncated"))||P.WantsSnapshotField(TEXT("inventory_revision"))||P.WantsSnapshotField(TEXT("appraisal_revision")))ExtendItemInventorySnapshot(Result);
        Result->SetNumberField(TEXT("level"),V.Level);Result->SetNumberField(TEXT("action_serial"),ActionSerial);
        Result->SetNumberField(TEXT("action_error"),LastActionError);Result->SetNumberField(TEXT("last_spell"),LastCompletedSpell);
        Result->SetBoolField(TEXT("last_spell_confirmed"),LastSpellConfirmed);
        if(P.WantsSnapshotField(TEXT("action_events")))Result->SetArrayField(TEXT("action_events"),ActionOutcomes);
        if(auto Session=C->GetSession())
        {
            if(P.WantsSnapshotField(TEXT("combat_kill_serial")))Result->SetNumberField(TEXT("combat_kill_serial"),Session->GetCombatKillSerial());
            Result->SetNumberField(TEXT("inventory_failure_serial"),Session->GetInventoryFailureSerial());
            Result->SetNumberField(TEXT("inventory_failure_item"),uint32(Session->GetInventoryFailureItem()));
            Result->SetNumberField(TEXT("inventory_failure_error"),Session->GetInventoryFailureError());
        }
    }
    ACE_PLUGIN_MARK("Public:hunt_ledger");
    if(DataAllowed && P.WantsSnapshotField(TEXT("hunt_ledger")) && UpdateLedgerCharacter())
    {
        const double Now=FPlatformTime::Seconds();
        const auto Recent=HuntLedger.LastFiveMinutes(Now);
        auto Hunt=MakeShared<FJsonObject>();
        Hunt->SetNumberField(TEXT("elapsed_seconds"),HuntLedger.Elapsed(Now));
        Hunt->SetNumberField(TEXT("xp"),HuntLedger.XP);
        Hunt->SetNumberField(TEXT("luminance"),HuntLedger.Lum);
        Hunt->SetNumberField(TEXT("xp_last_five_minutes"),Recent.XP);
        Hunt->SetNumberField(TEXT("luminance_last_five_minutes"),Recent.Lum);
        Result->SetObjectField(TEXT("hunt_ledger"),Hunt);
    }
    ACE_PLUGIN_MARK("Public:supply_ledger");
    if(DataAllowed && P.WantsSnapshotField(TEXT("supply_ledger")) && UpdateLedgerCharacter())
    {
        UpdateLedgers();
        TArray<TSharedPtr<FJsonValue>> Supplies;
        for(const auto& Supply:LedgerSupplies)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("name"),Supply.Name);
            Row->SetNumberField(TEXT("wcid"),uint32(Supply.ClassId));
            Row->SetNumberField(TEXT("count"),Supply.Count);
            Row->SetNumberField(TEXT("icon"),uint32(Supply.Icon));
            Row->SetNumberField(TEXT("overlay"),uint32(Supply.Overlay));
            Row->SetNumberField(TEXT("underlay"),uint32(Supply.Underlay));
            Row->SetNumberField(TEXT("effects"),uint32(Supply.Effects));
            Row->SetNumberField(TEXT("item_type"),uint32(Supply.ItemType));
            Supplies.Add(MakeShared<FJsonValueObject>(Row));
        }
        Result->SetArrayField(TEXT("supply_ledger"),Supplies);
    }
    ACE_PLUGIN_MARK("Public:airborne");
    if(DataAllowed && P.WantsSnapshotField(TEXT("airborne")))
    {
        const auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        if(PC)Result->SetBoolField(TEXT("airborne"),PC->IsJumpAirborne());
    }
    ACE_PLUGIN_MARK("Public:character_enchantments");
    if(DataAllowed && P.SelectiveSnapshot && P.WantsSnapshotField(TEXT("character_enchantments")))
    {
        auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
        auto* Dat=GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
        Result->SetArrayField(TEXT("character_enchantments"),ACEPluginEnchantments::Read(Client,Dat));
    }
    ACE_PLUGIN_MARK("Public:char_dids");
    if(DataAllowed && (P.WantsSnapshotField(TEXT("char_dids")) || P.WantsSnapshotField(TEXT("char_iids"))))
        if(auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession())
        {
            auto AddIds=[&](const TCHAR* Field,const TMap<uint32,uint32>& Ids)
            {
                if(!P.WantsSnapshotField(Field))return;
                auto Values=MakeShared<FJsonObject>();
                for(const auto& Pair:Ids)Values->SetNumberField(FString::FromInt(Pair.Key),double(Pair.Value));
                Result->SetObjectField(Field,Values);
            };
            AddIds(TEXT("char_dids"),Session->GetPlayerDataIds());
            AddIds(TEXT("char_iids"),Session->GetPlayerInstanceIds());
        }
    ACE_PLUGIN_MARK("Public:item_click");
    if(DataAllowed && (P.WantsSnapshotField(TEXT("item_click")) || P.WantsSnapshotField(TEXT("item_loot"))))
    {
        auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
        auto Add=[&](const TCHAR* Field,const TCHAR* Detail,const UACEClientSubsystem::FItemInfoEvent& E)
        {
            if(!P.WantsSnapshotField(Field) || !E.Guid || E.Player!=Client->GetPlayerGuid() || E.Session.Pin()!=Client->GetSession())return;
            auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("serial"),E.Serial);Row->SetNumberField(TEXT("id"),uint32(E.Guid));
            if(E.WCID)Row->SetNumberField(TEXT("wcid"),uint32(E.WCID));
            Row->SetStringField(Detail,E.Detail);Result->SetObjectField(Field,Row);
        };
        Add(TEXT("item_click"),TEXT("button"),Client->LastItemClick);
        Add(TEXT("item_loot"),TEXT("rule"),Client->LastLootItem);
    }
    ACE_PLUGIN_MARK("Public:physics_object_ids");
    if(DataAllowed && !bLazyPublicSnapshot && P.WantsSnapshotField(TEXT("physics_object_ids")))
        if(auto Value=BuildLazySnapshotField(P,TEXT("physics_object_ids")))Result->SetField(TEXT("physics_object_ids"),Value);
    ACE_PLUGIN_MARK("Public:xp_training");
    if (DataAllowed && P.SnapshotFields.Contains(TEXT("xp_training")))
    {
        const auto& V = GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetPlayerVitalsView();
        if (V.bValid)
        {
            auto Training = MakeShared<FJsonObject>();
            Training->SetNumberField(TEXT("available"), V.AvailableExperience);
            auto Attributes = MakeShared<FJsonObject>();
            auto AttributeSpent = MakeShared<FJsonObject>();
            for (int32 Id = 1; Id <= 6; ++Id)
            {
                const FString Key = FString::FromInt(Id);
                Attributes->SetNumberField(Key, V.GetAttributeRanks(Id));
                AttributeSpent->SetNumberField(Key, V.GetAttributeXpSpent(Id));
            }
            Training->SetObjectField(TEXT("attribute_spent"), AttributeSpent);
            Training->SetObjectField(TEXT("attributes"), Attributes);
            auto Vitals = MakeShared<FJsonObject>();
            Vitals->SetNumberField(TEXT("Health"), V.HealthRanks);
            Vitals->SetNumberField(TEXT("Stamina"), V.StaminaRanks);
            Vitals->SetNumberField(TEXT("Mana"), V.ManaRanks);
            Training->SetObjectField(TEXT("vitals"), Vitals);
            auto VitalSpent = MakeShared<FJsonObject>();
            VitalSpent->SetNumberField(TEXT("Health"), V.HealthXpSpent);
            VitalSpent->SetNumberField(TEXT("Stamina"), V.StaminaXpSpent);
            VitalSpent->SetNumberField(TEXT("Mana"), V.ManaXpSpent);
            Training->SetObjectField(TEXT("vital_spent"), VitalSpent);
            auto Skills = MakeShared<FJsonObject>();
            for (const auto& Skill : V.Skills)
            {
                auto Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("ranks"), Skill.Ranks);
                Row->SetNumberField(TEXT("spent"), Skill.XpSpent);
                Row->SetNumberField(TEXT("training"), Skill.AdvancementClass);
                Skills->SetObjectField(FString::FromInt(Skill.SkillId), Row);
            }
            Training->SetObjectField(TEXT("skills"), Skills);
            Result->SetObjectField(TEXT("xp_training"), Training);
        }
    }
    ACE_PLUGIN_MARK("Public:ucm_vt_settings");
    if (DataAllowed && P.SnapshotFields.Contains(TEXT("ucm_vt_settings")))
    {
        auto Options = MakeShared<FJsonObject>();
        const auto UCM = Find(TEXT("ucm"));
        if (UCM && UCM->Profile)
        {
            for(const auto& Option:ACEPluginVTOptions::Options)
                if(auto Value=ACEPluginVTOptions::Read(Option,[&](const TCHAR* Key){return UCM->Profile->TryGetField(Key);}))
                    Options->SetField(Option.Name,Value);
        }
        Result->SetObjectField(TEXT("ucm_vt_settings"), Options);
    }
    ACE_PLUGIN_MARK("Public:ucm_weapon_selection");
    if(DataAllowed && P.WantsSnapshotField(TEXT("ucm_weapon_selection")))
    {
        auto Selection=MakeShared<FJsonObject>();
        const auto UCM=Find(TEXT("ucm"));
        if(UCM && UCM->Profile)
            for(const TCHAR* Key:{TEXT("weapons"),TEXT("weapon_items")})
                if(auto Value=UCM->Profile->TryGetField(Key))Selection->SetField(Key,Value);
        Result->SetObjectField(TEXT("ucm_weapon_selection"),Selection);
    }
    ACE_PLUGIN_MARK("Public:ucm_spell_margins");
    if(DataAllowed && P.WantsSnapshotField(TEXT("ucm_spell_margins")))
    {
        const auto UCM=Find(TEXT("ucm"));
        auto Margins=MakeShared<FJsonObject>();
        const TSharedPtr<FJsonObject> Profile=UCM ? UCM->Profile : nullptr;
        Margins->SetNumberField(TEXT("hunt"),N(Profile,TEXT("skill_margin"),30));
        Margins->SetNumberField(TEXT("buff"),N(Profile,TEXT("buff_skill_margin"),5));
        Result->SetObjectField(TEXT("ucm_spell_margins"),Margins);
    }
    ACE_PLUGIN_MARK("Public:char_positions");
    if(DataAllowed && P.WantsSnapshotField(TEXT("char_positions")))
    {
        if(auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession())
        {
            auto Positions=MakeShared<FJsonObject>();
            for(const auto& Pair:Session->GetPlayerPositionQualities())
            {
                const auto& Position=Pair.Value;
                if(Position.Location.ContainsNaN() || Position.RotationXYZ.ContainsNaN() || !FMath::IsFinite(Position.RotationW))continue;
                auto Row=MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("cell"),uint32(Position.CellId));
                Row->SetNumberField(TEXT("x"),Position.Location.X);
                Row->SetNumberField(TEXT("y"),Position.Location.Y);
                Row->SetNumberField(TEXT("z"),Position.Location.Z);
                Row->SetNumberField(TEXT("qw"),Position.RotationW);
                Row->SetNumberField(TEXT("qx"),Position.RotationXYZ.X);
                Row->SetNumberField(TEXT("qy"),Position.RotationXYZ.Y);
                Row->SetNumberField(TEXT("qz"),Position.RotationXYZ.Z);
                Positions->SetObjectField(FString::FromInt(Pair.Key),Row);
            }
            Result->SetObjectField(TEXT("char_positions"),Positions);
        }
    }
    ACE_PLUGIN_MARK("Public:attributes");
    if(DataAllowed && P.WantsSnapshotField(TEXT("attributes")))
    {
        const auto& Vitals=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetPlayerVitalsView();
        auto Attributes=MakeShared<FJsonObject>();
        for(int32 Id=1;Id<=6;++Id)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("base"),Vitals.GetAttributeBase(Id));
            Row->SetNumberField(TEXT("current"),Vitals.GetAttributeCurrent(Id));
            Attributes->SetObjectField(FString::FromInt(Id),Row);
        }
        Result->SetObjectField(TEXT("attributes"),Attributes);
    }
    ACE_PLUGIN_MARK("Public:character_name");
    if(DataAllowed && P.WantsSnapshotField(TEXT("character_name")))
        if(auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession())Result->SetStringField(TEXT("character_name"),Session->GetPlayerName());
    // Preserve the extended position (global coordinates) and merge observer data.
    for(const auto& Pair:Common->Values)if(Pair.Key!=TEXT("position")||!Result->HasField(Pair.Key))Result->SetField(Pair.Key,Pair.Value);
    ACE_PLUGIN_MARK("Public:chat");
    if(!P.Permissions.Contains(TEXT("chat")))Result->RemoveField(TEXT("meta_chat"));
    Result->SetBoolField(TEXT("window_chrome_hidden"),IsPluginWindowChromeHidden(P.Id));
    Result->SetArrayField(TEXT("log"),P.LogEntries);
    Result->SetStringField(TEXT("profile_name"),P.ProfileName);
    Result->SetStringField(TEXT("waiting_action"),P.WaitAction);
    ACE_PLUGIN_MARK("Public:L352");
    if(!P.ScrollPanel()&&P.PanelSize.X>0&&P.PanelSize.Y>0)
    {
        auto Panel=MakeShared<FJsonObject>();Panel->SetNumberField(TEXT("width"),P.PanelSize.X);Panel->SetNumberField(TEXT("height"),P.PanelSize.Y);
        Result->SetObjectField(TEXT("panel"),Panel);
    }
    ACE_PLUGIN_MARK("Public:activity_failure");
    if(P.ActivityFailure){Result->SetObjectField(TEXT("activity_failure"),P.ActivityFailure);P.ActivityFailure.Reset();}
    auto Capabilities=MakeShared<FJsonObject>();for(const auto& Permission:P.Permissions)Capabilities->SetBoolField(Permission,true);
    ACE_PLUGIN_MARK("Public:state");
    if(P.Permissions.Contains(TEXT("state")) && P.Permissions.Contains(TEXT("profiles")))Capabilities->SetBoolField(TEXT("global_variables"),true);
    ACE_PLUGIN_MARK("Public:data");
    if(P.Permissions.Contains(TEXT("data")))Capabilities->SetBoolField(TEXT("pet_owner_id"),true);
    ACE_PLUGIN_MARK("Public:chat");
    if(P.Permissions.Contains(TEXT("chat")) && P.Permissions.Contains(TEXT("state")))
        Capabilities->SetBoolField(TEXT("chat_file_log"),true);
    ACE_PLUGIN_MARK("Public:ucm_meta_views");
    if(P.WantsSnapshotField(TEXT("ucm_meta_views")) && P.Permissions.Contains(TEXT("ui")))
    {
        TArray<TSharedPtr<FJsonValue>> Views;
        const auto UCM=Find(TEXT("ucm"));
        if(UCM && UCM->Enabled && UCM->Running && UCM->IsPolicy())
            for(const auto& V:UCM->MetaViews)
                if(V && V->Type==EJson::Object)Views.Add(MakeShared<FJsonValueObject>(MetaPresentation(V->AsObject(),true)));
        Result->SetArrayField(TEXT("ucm_meta_views"),Views);
    }
    ACE_PLUGIN_MARK("Public:ucm_route_preview");
    if(P.WantsSnapshotField(TEXT("ucm_route_preview")) && P.Permissions.Contains(TEXT("markers")))
    {
        const auto Policy=PolicyPlugin();
        if(Policy && Policy->Id==TEXT("ucm") && Policy->Enabled && Policy->Profile)
        {
            bool Visible=true;
            Policy->Profile->TryGetBoolField(TEXT("route_preview"),Visible);
            Result->SetBoolField(TEXT("ucm_route_preview"),Visible);
        }
    }
    ACE_PLUGIN_MARK("Public:ui");
    if(P.Permissions.Contains(TEXT("ui")) && P.Permissions.Contains(TEXT("markers")))
        Capabilities->SetBoolField(TEXT("nametag_layout"),true);
    ACE_PLUGIN_MARK("Public:inventory");
    if(P.Companion && P.Permissions.Contains(TEXT("inventory")) && P.Permissions.Contains(TEXT("profiles")))Capabilities->SetBoolField(TEXT("trade_accept"),true);
    ACE_PLUGIN_MARK("Public:cast");
    if(P.Companion && P.Permissions.Contains(TEXT("cast")))
    {
        Capabilities->SetBoolField(TEXT("companion_cast"),true);
        if(P.WantsSnapshotField(TEXT("cast_busy")))
        {
            auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
            const auto Session=Client->GetSession();
            const auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
            Result->SetBoolField(TEXT("cast_busy"),!Session || !PC || PendingSpell || ConfirmedBuffAckAt ||
                InventoryInteractionPending() || P.CombatTransitionIntent || !PhysicalAttackOwner.IsEmpty() ||
                Client->IsUseBusy() || Client->IsInPortalSpace() || Session->IsCursorBusy() || Session->IsServerAttackInProgress() ||
                PC->IsWorldTransitionActive() || PC->IsPluginJumpPending() || FPlatformTime::Seconds()<P.NextAction);
        }
    }
    ACE_PLUGIN_MARK("Public:ui");
    if(P.Companion && P.Permissions.Contains(TEXT("ui")))
    {
        auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        auto* Binder=PC ? PC->GetActionDeckBinder() : nullptr;
        if(Binder && Binder->GetChatDraftWindow()!=INDEX_NONE)Capabilities->SetBoolField(TEXT("chatbox_paste"),true);
    }
    ACE_PLUGIN_MARK("Public:mini_window");
    if(P.Companion && P.Provides.Contains(TEXT("mini_window")) && P.Permissions.Contains(TEXT("ui")))Capabilities->SetBoolField(TEXT("mini_remote"),true);
    ACE_PLUGIN_MARK("Public:markers");
    if(P.Companion && P.Permissions.Contains(TEXT("markers")))Capabilities->SetBoolField(TEXT("route_style"),true);
    ACE_PLUGIN_MARK("Public:inventory");
    if(P.Companion && P.Permissions.Contains(TEXT("inventory")) && P.Permissions.Contains(TEXT("commands")))Capabilities->SetBoolField(TEXT("equipment_profile_load"),true);
    ACE_PLUGIN_MARK("Public:chat_aliases");
    if(ACEPluginChatAliases::Allowed(P))Capabilities->SetBoolField(TEXT("chat_aliases"),true);
    Result->SetObjectField(TEXT("capabilities"),Capabilities);
    ACE_PLUGIN_MARK("Public:client_messaging");
    if(P.Permissions.Contains(TEXT("client_messaging"))&&P.WantsSnapshotField(TEXT("client_bus")))
        Result->SetObjectField(TEXT("client_bus"),ClientMessagingSnapshot(P));
    ACE_PLUGIN_MARK("Public:ucm_running");
    if(P.WantsSnapshotField(TEXT("ucm_running")) || P.WantsSnapshotField(TEXT("ucm_meta")) || P.WantsSnapshotField(TEXT("ucm_meta_state")))
    {
        const auto UCM=Find(TEXT("ucm"));
        Result->SetBoolField(TEXT("ucm_running"),UCM && UCM->Running);
        FString Meta;
        if(UCM && UCM->ProfileLinks)UCM->ProfileLinks->TryGetStringField(TEXT("Metas"),Meta);
        Meta.RemoveFromEnd(TEXT(".met"),ESearchCase::CaseSensitive);
        Result->SetStringField(TEXT("ucm_meta"),Meta);
        Result->SetStringField(TEXT("ucm_meta_state"),UCM && !UCM->MetaState.IsEmpty()?UCM->MetaState:TEXT("Default"));
    }
    auto Owner=PolicyPlugin();Result->SetStringField(TEXT("automation_owner"),Owner&&Owner->Running?Owner->Id:FString());
    ACE_PLUGIN_MARK("Public:L423");
    if(P.IsPolicy()&&P.Running&&Owner.Get()==&P)
    {
        if(P.Permissions.Contains(TEXT("inventory")))ExtendUCMCraftSnapshot(Result);
        if(P.Permissions.Contains(TEXT("combat")))ExtendUCMCombatSnapshot(Result);
        if(P.Permissions.Contains(TEXT("fellowship"))&&P.Permissions.Contains(TEXT("say"))&&P.Permissions.Contains(TEXT("chat")))
            Result->SetArrayField(TEXT("fellowship_tells"),FellowshipTells);
    }
    ACE_PLUGIN_MARK("Public:L430");
    if(P.SelectiveSnapshot)
    {
        static const TSet<FString> Required={TEXT("api"),TEXT("time"),TEXT("unix_time"),TEXT("player"),TEXT("server"),TEXT("state"),TEXT("error"),TEXT("events"),TEXT("capabilities")};
        for(auto It=Result->Values.CreateIterator();It;++It)
        {
            const FString Key(It.Key());
            if(!Required.Contains(Key)&&!P.SnapshotFields.Contains(Key))It.RemoveCurrent();
        }
    }
    return Result;
}

bool UACEPluginSubsystem::ApplyPublicOutput(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& O,FString& Error)
{
    ACE_PLUGIN_SCOPE("Apply");
    if(O && O->HasField(TEXT("retail_motion")))
    {
        double Mask=0;
        if(!P.Companion || !P.Permissions.Contains(TEXT("commands")) ||
            !O->TryGetNumberField(TEXT("retail_motion"),Mask) || !RetailMotion.Apply(P.Id,Mask))
        {Error=TEXT("Invalid or unauthorized retail motion");return false;}
    }
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    const TArray<TSharedPtr<FJsonValue>>* Views=nullptr;
    ACE_PLUGIN_MARK("Apply:meta_views");
    if(O->HasField(TEXT("meta_views")))
    {
        const bool Mini=P.Companion&&P.Provides.Contains(TEXT("mini_window"))&&P.Permissions.Contains(TEXT("ui"));
        if((!Mini && (P.Id!=TEXT("ucm") || !P.IsPolicy())) || !O->TryGetArrayField(TEXT("meta_views"),Views) || Views->Num()>(Mini?1:8))
        { Error=TEXT("Invalid UCM meta views"); return false; }
        TSet<FString> Names;
        for(const auto& Value:*Views)
        {
            const auto View=Value.IsValid()&&Value->Type==EJson::Object?Value->AsObject():nullptr;
            const FString Name=View?S(View,TEXT("name")):FString();
            const TArray<TSharedPtr<FJsonValue>>* Controls=nullptr;
            if((Mini && Name!=TEXT("MiniRemoteH") && Name!=TEXT("MiniRemoteV")) || Name.IsEmpty() || Name.Len()>64 || Names.Contains(Name) ||
                !View->TryGetArrayField(TEXT("controls"),Controls) || Controls->Num()>64)
            { Error=TEXT("Invalid UCM meta view definition"); return false; }
            int32 Ordinal=0;
            for(const auto& Control:*Controls)
            {
                if(!Control.IsValid() || Control->Type!=EJson::Object)
                { Error=TEXT("Invalid UCM meta control"); return false; }
                const auto Node=Control->AsObject();
                const FString Key=S(Node,TEXT("name"));
                if(Key.Len()>64 || (Node->HasField(TEXT("control_index")) && (!Node->HasTypedField<EJson::Number>(TEXT("control_index")) || N(Node,TEXT("control_index"),-1)!=Ordinal+1)) || S(Node,TEXT("text")).Len()>256)
                { Error=TEXT("Invalid UCM meta control name or text"); return false; }
                ++Ordinal;
            }
            Names.Add(Name);
        }
    }
    ACE_PLUGIN_MARK("Apply:runtime_route");
    if(O->HasField(TEXT("runtime_route"))&&!P.Permissions.Contains(TEXT("navigation")))
    {Error=TEXT("runtime_route requires navigation permission");return false;}
    ACE_PLUGIN_MARK("Apply:helper_updates");
    if(B(O,TEXT("helper_updates"),false)&&!P.Permissions.Contains(TEXT("fellowship")))
    {Error=TEXT("helper_updates requires fellowship permission");return false;}
    const FString Action=S(O,TEXT("action"));
    const FString Permission=Action==TEXT("profile_load")?TEXT("profiles"):
        Action==TEXT("buff_request_start")||Action==TEXT("buff_request_done")?TEXT("say"):
        Action==TEXT("force_buff_done")?TEXT("cast"):Action==TEXT("pause_navigation")?TEXT("navigation"):FString();
    ACE_PLUGIN_MARK("Apply:L489");
    if(!Permission.IsEmpty()&&!P.Permissions.Contains(Permission)){Error=TEXT("Missing permission: ")+Permission;return false;}
    ACE_PLUGIN_MARK("Apply:L490");
    if(!ApplyCompanionOutput(P,O,Error))return false;
    ACE_PLUGIN_MARK("Apply:L491");
    if(!P.Running)return true;
    ACE_PLUGIN_MARK("Apply:L492");
    if(!ApplyClientMessaging(P,O,Error))return false;
    const TSharedPtr<FJsonObject>* Patch=nullptr;
    ACE_PLUGIN_MARK("Apply:profile_patch");
    if(O->HasField(TEXT("profile_patch")))
    {
        if(!P.Permissions.Contains(TEXT("profiles"))||!O->TryGetObjectField(TEXT("profile_patch"),Patch)){Error=TEXT("profile_patch requires profiles permission and an object");return false;}
        auto Updated=MakeShared<FJsonObject>(*P.Profile);
        bool Changed=false;
        for(const auto& Pair:(*Patch)->Values)
        {if(!Updated->HasField(Pair.Key)||!FJsonValue::CompareEqual(*Updated->Values[Pair.Key],*Pair.Value))Changed=true;Updated->SetField(Pair.Key,Pair.Value);}
        if(!ValidatePublicProfile(Updated)){Error=TEXT("Invalid native profile structure");return false;}
        // One patch updates runtime configuration. Persistence is an explicit save request.
        if(Changed){if(P.IsPolicy())Updated->SetNumberField(TEXT("loot_revision"),N(P.Profile,TEXT("loot_revision"))+1);P.Profile=Updated;P.ResumeMetaPending=true;if(P.IsPolicy())RouteRebuiltAt=0;}
    }
    ACE_PLUGIN_MARK("Apply:L505");
    if(!ApplyPluginServices(P,O,Error))return false;
    ACE_PLUGIN_MARK("Apply:quest_tracker");
    if(O->HasField(TEXT("quest_tracker")))
    {
        const TSharedPtr<FJsonObject>* QuestPatch=nullptr;
        if(!P.Companion || FindProvider(TEXT("quest_tracker")).Get()!=&P ||
            !O->TryGetObjectField(TEXT("quest_tracker"),QuestPatch)){Error=TEXT("Invalid quest tracker publisher");return false;}
        if(!ACEPluginQuests::Apply(GetGameInstance(),*QuestPatch,Error))return false;
        bool Complete=false;
        if(QuestScript.Enabled&&(*QuestPatch)->TryGetBoolField(TEXT("complete"),Complete)&&Complete)
        {
            auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();const auto Session=C->GetSession();
            if(Session&&C->GetSessionState()==EACESessionState::InWorld&&C->GetPlayerGuid()&&P.Player==C->GetPlayerGuid()&&
                !FACEQuestScript::Ignore(Session->GetAccountName())&&!Session->GetAccountName().IsEmpty()&&!C->GetServerName().IsEmpty())
            {
                const auto Rows=ACEPluginQuests::Snapshot(GetGameInstance());
                if(!Rows||!Write(FACEQuestScript::Path(UserDirectory(),C->GetServerName(),Session->GetAccountName(),P.Player),Rows))
                {Error=TEXT("Could not save completed retail quest snapshot");return false;}
            }
        }
    }
    ACE_PLUGIN_MARK("Apply:L525");
    if(Views && P.Running)
    {
        P.MetaViews=*Views;
        ++P.MetaViewRevision;
    }
    return true;
}

bool UACEPluginSubsystem::ValidatePluginUI(const TArray<TSharedPtr<FJsonValue>>& Rows,FString& Error) const
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    TSet<FString> Ids;int Count=0;
    TFunction<bool(const TArray<TSharedPtr<FJsonValue>>&,int)> Visit;
    Visit=[&](const TArray<TSharedPtr<FJsonValue>>& Children,int Depth)
    {
        if(Depth>8){Error=TEXT("UI nesting exceeds eight levels");return false;}
        for(const auto& V:Children)
        {
            if(!V||V->Type!=EJson::Object||++Count>256){Error=TEXT("UI must contain at most 256 control objects");return false;}
            auto R=V->AsObject();const FString Id=S(R,TEXT("id")),Type=S(R,TEXT("type"),S(R,TEXT("action")).IsEmpty()?TEXT("text"):TEXT("button"));
            if(Id.IsEmpty()||Id.Len()>64||Ids.Contains(Id)||S(R,TEXT("text")).Len()>4096||S(R,TEXT("tooltip")).Len()>1024)
            {Error=TEXT("UI controls need unique IDs and bounded text");return false;}Ids.Add(Id);
            if(!TArray<FString>{TEXT("text"),TEXT("button"),TEXT("checkbox"),TEXT("slider"),TEXT("number"),TEXT("input"),TEXT("select"),TEXT("color"),TEXT("progress"),TEXT("icon"),TEXT("item_icon"),TEXT("image"),TEXT("row"),TEXT("column"),TEXT("section"),TEXT("tabs"),TEXT("overlay"),TEXT("frame")}.Contains(Type))
            {Error=TEXT("Unknown UI control: ")+Type;return false;}
            for(const TCHAR* Field:{TEXT("compact"),TEXT("auto_width"),TEXT("wrap"),TEXT("ellipsis"),TEXT("clickable"),TEXT("hide_when_pinned")})
                if(R->HasField(Field)&&!R->HasTypedField<EJson::Boolean>(Field))
                {Error=FString(Field)+TEXT(" must be a boolean");return false;}
            for(const TCHAR* Field:{TEXT("width"),TEXT("height"),TEXT("opacity"),TEXT("min_opacity"),TEXT("period"),TEXT("rotation"),TEXT("outline"),TEXT("glow"),TEXT("scale"),TEXT("offset_x"),TEXT("offset_y")})
            {
                if(!R->HasField(Field))continue;
                double Value=0;const FString Key(Field);
                const double Min=Key==TEXT("period")?.1:Key==TEXT("rotation")?-360.:Key==TEXT("scale")?.25:Key.StartsWith(TEXT("offset_"))?-2048.:0.;
                const double Max=Key==TEXT("opacity")||Key==TEXT("min_opacity")?1.:Key==TEXT("period")?60.:Key==TEXT("outline")||Key==TEXT("glow")?8.:Key==TEXT("rotation")?360.:Key==TEXT("scale")?4.:2048.;
                if(!R->HasTypedField<EJson::Number>(Field)||!R->TryGetNumberField(Field,Value)||!FMath::IsFinite(Value)||Value<Min||Value>Max)
                {Error=TEXT("Invalid visual field: ")+Key;return false;}
            }
            if(!TArray<FString>{TEXT(""),TEXT("blink"),TEXT("pulse"),TEXT("rotate")}.Contains(S(R,TEXT("effect")))){Error=TEXT("Unknown visual effect");return false;}
            if(!TArray<FString>{TEXT(""),TEXT("left"),TEXT("center"),TEXT("right")}.Contains(S(R,TEXT("align")))){Error=TEXT("Unknown text alignment");return false;}
            if(!TArray<FString>{TEXT(""),TEXT("top"),TEXT("center"),TEXT("bottom")}.Contains(S(R,TEXT("valign")))){Error=TEXT("Unknown row alignment");return false;}
            const FString Action=S(R,TEXT("action"));
            if(!Action.IsEmpty()&&!TArray<FString>{TEXT("event"),TEXT("select"),TEXT("select_item"),TEXT("waypoint"),TEXT("command"),TEXT("content_folder"),TEXT("sound_file")}.Contains(Action))
            {Error=TEXT("Unknown UI button action");return false;}
            if(Type==TEXT("color"))
            {
                FString Value; FLinearColor Parsed;
                if(!R->TryGetStringField(TEXT("value"),Value)||!ACEPluginColor::Parse(Value,Parsed))
                {Error=TEXT("Color controls need a named color, #RRGGBB or #RRGGBBAA value");return false;}
            }
            if(Type==TEXT("slider")||Type==TEXT("number"))
            {
                if(N(R,TEXT("min"))>N(R,TEXT("max"),100)||FMath::Abs(N(R,TEXT("min")))>1.e9||FMath::Abs(N(R,TEXT("max"),100))>1.e9||N(R,TEXT("step"),1)<=0)
                {Error=TEXT("Invalid numeric control bounds");return false;}
            }
            if(Type==TEXT("icon"))
            {const double Icon=N(R,TEXT("icon"));if(Icon<0||Icon>MAX_uint32||Icon!=FMath::FloorToDouble(Icon)){Error=TEXT("Invalid DAT icon ID");return false;}}
            if(Type==TEXT("item_icon"))
            {
                for(const TCHAR* Field:{TEXT("icon"),TEXT("overlay"),TEXT("underlay"),TEXT("effects"),TEXT("item_type")})
                {
                    if(!R->HasField(Field))continue;
                    double Value=0;
                    if(!R->HasTypedField<EJson::Number>(Field)||!R->TryGetNumberField(Field,Value)||!FMath::IsFinite(Value)||Value<0||Value>MAX_uint32||Value!=FMath::FloorToDouble(Value))
                    {Error=TEXT("Item icon fields must be unsigned 32-bit integers");return false;}
                }
            }
            if(Type==TEXT("image"))
            {const FString Asset=S(R,TEXT("asset"));if(Asset.IsEmpty()||Asset.Len()>128||Asset!=FPaths::GetCleanFilename(Asset)||!Asset.EndsWith(TEXT(".png"))){Error=TEXT("Images must name a PNG in this plugin's images folder");return false;}}
            if(Type==TEXT("select"))
            {
                const TArray<TSharedPtr<FJsonValue>>* Options=nullptr;
                if(!R->TryGetArrayField(TEXT("options"),Options)||Options->Num()>256){Error=TEXT("Select needs at most 256 string options");return false;}
                for(const auto& Option:*Options)if(Option->Type!=EJson::String||Option->AsString().Len()>256){Error=TEXT("Invalid select option");return false;}
            }
            const TArray<TSharedPtr<FJsonValue>>* Nested=nullptr;
            if(R->HasField(TEXT("children")))
            {
                if(!TArray<FString>{TEXT("row"),TEXT("column"),TEXT("section"),TEXT("tabs"),TEXT("overlay"),TEXT("frame")}.Contains(Type)||!R->TryGetArrayField(TEXT("children"),Nested)||!Visit(*Nested,Depth+1))return false;
            }
        }
        return true;
    };
    return Visit(Rows,0);
}

bool UACEPluginSubsystem::ClickPluginRow(const FString& Plugin,const FString& Id)
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    auto P=Find(Plugin);if(!P||!P->Running||!P->Enabled||!P->HasPresentation()||!P->Permissions.Contains(TEXT("ui")))return false;
    auto R=Control(P->PanelRows,Id);if(!R||!B(R,TEXT("enabled")))return false;
    const FString Type=S(R,TEXT("type"),S(R,TEXT("action")).IsEmpty()?TEXT("text"):TEXT("button"));
    if(Type!=TEXT("button")&&!B(R,TEXT("clickable"),false)&&!R->HasField(TEXT("action")))return false;
    if(B(R,TEXT("hide_when_pinned"),false)&&IsPluginWindowChromeHidden(Plugin))return false;
    FString Error;bool Ok=true;const FString Action=S(R,TEXT("action"),TEXT("event"));
    // The picker reports its own completion. In particular, an asynchronous
    // Linux dialog must not produce a successful click before a file is chosen.
    if(Action==TEXT("sound_file"))return ChoosePluginSound(*P,Id,Error);
    if(Action==TEXT("content_folder"))Ok=ChooseContentFolder(*P,Error);
    else if(Action!=TEXT("event"))
    {
        auto A=MakeShared<FJsonObject>(*R);if(Action==TEXT("command"))A->SetStringField(TEXT("text"),S(R,TEXT("command")));
        Ok=CompanionAction(*P,A,Error);
    }
    auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("type"),TEXT("click"));E->SetStringField(TEXT("id"),Id);E->SetBoolField(TEXT("ok"),Ok);E->SetStringField(TEXT("error"),Error);QueuePluginEvent(*P,E);
    if(!Ok)P->CompanionError=Error;return Ok;
}

bool UACEPluginSubsystem::ChangePluginControl(const FString& Plugin,const FString& Id,const TSharedPtr<FJsonValue>& Value)
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    auto P=Find(Plugin);if(!P||!P->Running||!P->Enabled||!P->Permissions.Contains(TEXT("ui"))||!Value)return false;
    auto R=Control(P->PanelRows,Id);if(!R||!B(R,TEXT("enabled")))return false;
    auto Accepted=Value;const FString Type=S(R,TEXT("type"));
    if(Type==TEXT("checkbox")){if(Value->Type!=EJson::Boolean)return false;}
    else if(Type==TEXT("color"))
    {
        FLinearColor Parsed;
        if(Value->Type!=EJson::String||!ACEPluginColor::Parse(Value->AsString(),Parsed))return false;
        Accepted=MakeShared<FJsonValueString>(ACEPluginColor::Encode(Parsed));
    }
    else if(Type==TEXT("input")||Type==TEXT("select"))
    {
        if(Value->Type!=EJson::String||Value->AsString().Len()>1024)return false;
        if(Type==TEXT("select"))
        {const TArray<TSharedPtr<FJsonValue>>* Options=nullptr;if(!R->TryGetArrayField(TEXT("options"),Options)||!Options->ContainsByPredicate([&](const auto& V){return V->AsString()==Value->AsString();}))return false;}
    }
    else if(Type==TEXT("slider")||Type==TEXT("number"))
    {
        if(Value->Type!=EJson::Number||!FMath::IsFinite(Value->AsNumber()))return false;
        const double Lo=N(R,TEXT("min")),Hi=N(R,TEXT("max"),100),Step=N(R,TEXT("step"),1);
        Accepted=MakeShared<FJsonValueNumber>(FMath::Clamp(Lo+FMath::RoundToDouble((FMath::Clamp(Value->AsNumber(),Lo,Hi)-Lo)/Step)*Step,Lo,Hi));
    }
    else return false;
    R->SetField(TEXT("value"),Accepted);
    // All open views should see the accepted (possibly snapped/clamped) value.
    // A revision updates retained controls; it no longer replaces the panel.
    ++P->PanelRevision;
    auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("type"),TEXT("change"));E->SetStringField(TEXT("id"),Id);E->SetField(TEXT("value"),Accepted);QueuePluginEvent(*P,E);return true;
}

bool UACEPluginSubsystem::ApplyPluginServices(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& O,FString& Error)
{
    using namespace ACEPluginPublicAPIPrivate; using ACEPluginPublicAPIPrivate::S; using ACEPluginPublicAPIPrivate::N;
    const TArray<TSharedPtr<FJsonValue>>* Requests=nullptr;
    if(!O->HasField(TEXT("requests")))return true;
    if(!O->TryGetArrayField(TEXT("requests"),Requests)||Requests->Num()>4){Error=TEXT("At most four service requests per callback");return false;}
    for(const auto& V:*Requests)if(V->Type!=EJson::Object||S(V->AsObject(),TEXT("id")).IsEmpty()||S(V->AsObject(),TEXT("id")).Len()>64)
    {Error=TEXT("Service requests need a short correlation ID");return false;}
    const double Now=FPlatformTime::Seconds();const bool Limited=Now<P.NextService;
    if(!Requests->IsEmpty()&&!Limited)P.NextService=Now+.5;
    for(const auto& V:*Requests)
    {
        auto R=V->AsObject();auto Reply=MakeShared<FJsonObject>();const FString Service=S(R,TEXT("service")),Op=S(R,TEXT("operation")),Key=S(R,TEXT("name"));
        Reply->SetStringField(TEXT("type"),TEXT("result"));Reply->SetStringField(TEXT("id"),S(R,TEXT("id")));bool Ok=false;FString Failure;
        const FString Permission=Service==TEXT("sound")?TEXT("sound"):Service==TEXT("content")?TEXT("admin_content"):Service==TEXT("profiles")||Service==TEXT("import")||Service==TEXT("trade_allowlist")?TEXT("profiles"):
            (Service==TEXT("inventory_counts")||Service==TEXT("spell_tabs"))?TEXT("data"):Service==TEXT("waypoint")?TEXT("waypoint"):Service==TEXT("route")?(Op==TEXT("set_preview_visible")?TEXT("markers"):TEXT("navigation")):
            Service==TEXT("force_buff")?TEXT("cast"):(Service==TEXT("window")||Service==TEXT("notice")||Service==TEXT("meta_view_control"))?TEXT("ui"):Service==TEXT("policy")?TEXT("commands"):Service==TEXT("chat")?TEXT("say"):FString();
        if(Limited)Failure=TEXT("Service rate limit; retry after 0.5 seconds");
        else if(!Permission.IsEmpty()&&!P.Permissions.Contains(Permission))Failure=TEXT("Missing permission: ")+Permission;
        else if(Service==TEXT("resources")&&Op==TEXT("read"))
        {
            const FString Path=FPaths::ConvertRelativePathToFull(P.Directory/TEXT("data")/Key);
            const double Offset=N(R,TEXT("offset"));
            if(ACEPluginCatalog::IsDataFile(Key)&&Offset>=0&&Offset<=8*1024*1024&&Offset==FMath::FloorToDouble(Offset))
            {
                bool Linked=false;
                for(FString Test=Path;!Test.IsEmpty();)
                {
                    if(ACEPluginCatalog::IsLinked(Test)){Linked=true;break;}
                    const FString Parent=FPaths::GetPath(Test);if(Parent==Test)break;Test=Parent;
                }
                TUniquePtr<FArchive> File(Linked?nullptr:IFileManager::Get().CreateFileReader(*Path));
                if(File&&File->TotalSize()<=8*1024*1024&&Offset<=File->TotalSize())
                {
                    File->Seek(int64(Offset));
                    const int32 Count=int32(FMath::Min<int64>(16384,File->TotalSize()-int64(Offset)));
                    TArray<uint8> Bytes;Bytes.SetNumZeroed(Count+1);
                    File->Serialize(Bytes.GetData(),Count);
                    int32 Length=Count;
                    if(int64(Offset)+Count<File->TotalSize())
                    {
                        // Read one lookahead byte to avoid splitting a UTF-8 character.
                        File->Serialize(Bytes.GetData()+Count,1);
                        while(Length>0&&(Bytes[Length]&0xC0)==0x80)--Length;
                    }
                    if(!File->IsError()&&(!Count||(Length>0&&(Bytes[0]&0xC0)!=0x80)))
                    {
                        FUTF8ToTCHAR Decoded(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()),Length);
                        Reply->SetStringField(TEXT("text"),FString(Decoded.Length(),Decoded.Get()));
                        Reply->SetNumberField(TEXT("next_offset"),Offset+Length);
                        Reply->SetBoolField(TEXT("eof"),Offset+Length==File->TotalSize());
                        Ok=true;
                    }
                }
            }
            if(!Ok)Failure=TEXT("Choose a packaged UTF-8 file in data/ and use its returned byte offset.");
        }
        else if(Service==TEXT("login_roster") && (Op==TEXT("next") || Op==TEXT("clear")))
        {
            const auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession();
            if(!P.Companion || !P.Permissions.Contains(TEXT("commands")) || !Session || Session->GetState()!=EACESessionState::InWorld)
                Failure=TEXT("Selecting the next login requires commands access and an active character");
            else if(Op==TEXT("clear")){Session->ClearNextLogin();Ok=true;Reply->SetStringField(TEXT("message"),TEXT("Next login cleared."));}
            else
            {
                bool Relative=false,Loop=false;
                R->TryGetBoolField(TEXT("relative"),Relative);R->TryGetBoolField(TEXT("loop"),Loop);
                FString Message;Ok=Session->PrepareNextLogin(Key,Relative,Loop,Message);
                if(Ok)Reply->SetStringField(TEXT("message"),Message);else Failure=Message;
            }
        }
        else if(Service==TEXT("login_roster") && Op==TEXT("list"))
        {
            const auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession();
            if(!P.Companion || !P.Permissions.Contains(TEXT("data")) || !Session || Session->GetState()!=EACESessionState::InWorld)
                Failure=TEXT("Character roster requires an active character and data access");
            else
            {
                TArray<TSharedPtr<FJsonValue>> Rows;
                const auto& Characters=Session->GetCharacters();
                for(int32 Index=0;Index<Characters.Num();++Index)
                {
                    const auto& Character=Characters[Index];
                    if(Character.DeleteSeconds!=0)continue;
                    auto Row=MakeShared<FJsonObject>();
                    Row->SetStringField(TEXT("name"),Character.Name);
                    Row->SetNumberField(TEXT("id"),uint32(Character.CharacterId));
                    Row->SetNumberField(TEXT("index"),Index);
                    Rows.Add(MakeShared<FJsonValueObject>(Row));
                }
                Reply->SetArrayField(TEXT("characters"),Rows);Ok=true;
            }
        }
        else if(Service==TEXT("meta_view_control"))
        {
            const auto UCM=Find(TEXT("ucm"));
            const FString View=S(R,TEXT("view")),Name=S(R,TEXT("control"));
            const auto Value=R->TryGetField(TEXT("value"));
            if(!UCM || !UCM->Enabled || !UCM->Running || !UCM->IsPolicy())Failure=TEXT("UCM meta is not running");
            else if(View.IsEmpty() || View.Len()>64 || Name.IsEmpty() || Name.Len()>64 || !FindMetaControl(UCM->MetaViews,View,Name))
                Failure=TEXT("Unknown meta view or control");
            else if(!Value || !((Op==TEXT("visible") && Value->Type==EJson::Boolean)
                || (Op==TEXT("label") && Value->Type==EJson::String && Value->AsString().Len()<=256)))
                Failure=TEXT("Expected a control label or a boolean visibility");
            else if(UCM->PluginEvents.Num()>=64)Failure=TEXT("UCM event queue is full");
            else
            {
                auto Event=MakeShared<FJsonObject>();
                Event->SetStringField(TEXT("type"),TEXT("meta_view_edit"));Event->SetStringField(TEXT("view"),View);
                Event->SetStringField(TEXT("control"),Name);Event->SetStringField(TEXT("operation"),Op);Event->SetField(TEXT("value"),Value);
                QueuePluginEvent(*UCM,Event);Ok=true;
            }
        }
        else if(Service==TEXT("trade_allowlist"))
        {
            auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
            FACEWorldObject Partner;
            if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) || !C->GetSession() ||
                (Op==TEXT("match") && (N(R,TEXT("target"))!=double(uint32(C->GetTradePartnerGuid())) || !ACEPluginTradeAcceptance::CanAccept(*C,S(R,TEXT("offer_token")),N(R,TEXT("stamp")),C->GetTradePartnerGuid(),true) ||
                    !C->GetWorldObject(C->GetTradePartnerGuid(),Partner))))
                Failure=TEXT("AutoTrade list or current partner unavailable");
            else Ok=ACEPluginTradeAcceptance::Lists(UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library"),
                C->GetServerName(),C->GetSession()->GetPlayerName(),Partner.Name,Op,S(R,TEXT("scope")),S(R,TEXT("pattern")),Reply,Failure);
        }
        else if(Service==TEXT("prep_confirmation"))
        {
            auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();auto Session=Client->GetSession();
            const double Seconds=N(R,TEXT("seconds"));
            if(!P.Permissions.Contains(TEXT("confirm"))||!P.Companion||!P.Enabled||!P.Running
                ||!Session||Session!=P.VMSession.Pin()||P.Player!=Client->GetPlayerGuid()||Session->GetState()!=EACESessionState::InWorld)
                Failure=TEXT("PrepClick requires confirmation permission on the active character");
            else if(Op==TEXT("stop")){Session->CancelPreparedConfirmation();Ok=true;Reply->SetStringField(TEXT("message"),TEXT("Stopped watching for confirmations"));}
            else if((Op==TEXT("yes")||Op==TEXT("no"))&&FMath::IsFinite(Seconds)&&Seconds>=0&&Seconds<=3600&&FMath::FloorToDouble(Seconds)==Seconds
                &&Session->PrepareNextConfirmation(Op==TEXT("yes"),int32(Seconds)))
            {Ok=true;Reply->SetStringField(TEXT("message"),FString::Printf(TEXT("Will click %s on the next confirmation within %d seconds"),*Op,int32(Seconds)));}
            else Failure=TEXT("Invalid PrepClick answer or time window");
        }
        else if(Service==TEXT("landblock_spawns")&&P.Companion&&P.Permissions.Contains(TEXT("profiles"))&&P.Permissions.Contains(TEXT("state")))
            Ok=ACEPluginLSD::Request(UserDirectory(),R,Reply,Failure);
        else if(Service==TEXT("global_variables") && P.Permissions.Contains(TEXT("state")) && P.Permissions.Contains(TEXT("profiles")))
            Ok=ACEPluginGlobals::Request(UserDirectory(),P.Id,GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetServerName(),R,Reply,Failure);
        else if(Service==TEXT("spell_tabs") && (Op==TEXT("read")||Op==TEXT("clear")||Op==TEXT("replace")))
        {
            auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
            const auto Session=Client->GetSession();
            if(!Session||Session!=P.VMSession.Pin()||P.Player!=Client->GetPlayerGuid()||Session->GetState()!=EACESessionState::InWorld)
                Failure=TEXT("Spell tabs require the current character.");
            else if(Op!=TEXT("read"))
            {
                const TSharedPtr<FJsonObject>* Expected=nullptr;
                if(!P.Permissions.Contains(TEXT("commands"))||!R->TryGetObjectField(TEXT("expected"),Expected)||!Expected||!Expected->IsValid()
                    ||(*Expected)->Values.IsEmpty()||(*Expected)->Values.Num()>8)Failure=TEXT("Clearing spell tabs requires commands access and their previous contents.");
                else
                {
                    TMap<int32,TArray<int32>> Before;
                    for(const auto& Pair:(*Expected)->Values)
                    {
                        if(Pair.Key.Len()!=1||(*Pair.Key)[0]<TEXT('1')||(*Pair.Key)[0]>TEXT('8')||!Pair.Value.IsValid()||Pair.Value->Type!=EJson::String)
                        {Failure=TEXT("Invalid spell tab.");break;}
                        const int32 Index=(*Pair.Key)[0]-TEXT('1');
                        auto& List=Before.Add(Index);
                        for(int32 Id:Session->GetSpellBar(Index)){if(!Id)break;List.Add(Id);}
                        FString ExpectedIds;
                        for(int32 Id:List)
                        {
                            if(!ExpectedIds.IsEmpty())ExpectedIds+=TEXT(",");
                            ExpectedIds+=FString::FromInt(Id);
                        }
                        if(Pair.Value->AsString()!=ExpectedIds){Failure=TEXT("Spell tab changed. Run the command again.");break;}
                    }
                    if(Failure.IsEmpty())
                    {
                        TMap<int32,TArray<int32>> After;
                        if(Op==TEXT("replace"))
                        {
                            const TSharedPtr<FJsonObject>* Desired=nullptr;
                            if(!R->TryGetObjectField(TEXT("desired"),Desired)||!Desired||!Desired->IsValid()||(*Desired)->Values.Num()!=Before.Num())
                                Failure=TEXT("Incomplete requested spell tabs.");
                            else for(const auto& Pair:Before)
                            {
                                FString Csv;
                                if(!(*Desired)->TryGetStringField(FString::FromInt(Pair.Key+1),Csv)||Csv.Len()>65536){Failure=TEXT("Invalid spell tab contents.");break;}
                                TArray<FString> Parts;if(!Csv.IsEmpty())Csv.ParseIntoArray(Parts,TEXT(","),false);
                                auto& List=After.Add(Pair.Key);
                                TSet<int32> Unique;
                                auto* Dat=GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
                                for(const FString& Part:Parts)
                                {
                                    int32 Id=0;FString Name;uint32 Icon=0;
                                    if(!LexTryParseString(Id,*Part)||Id<=0||FString::FromInt(Id)!=Part||Unique.Contains(Id)
                                        ||(!Pair.Value.Contains(Id)&&(!Dat||!Dat->TryGetSpellInfo(Id,Name,Icon))))
                                    {Failure=TEXT("Unknown or duplicate spell in requested bar.");break;}
                                    Unique.Add(Id);List.Add(Id);
                                }
                                if(!Failure.IsEmpty())break;
                            }
                        }
                        if(Failure.IsEmpty())
                        {
                            for(const auto& Pair:Before)
                            {
                                const auto& Desired=After.FindOrAdd(Pair.Key);
                                int32 Same=0;while(Same<Pair.Value.Num()&&Same<Desired.Num()&&Pair.Value[Same]==Desired[Same])++Same;
                                for(int32 I=Pair.Value.Num()-1;I>=Same;--I)Session->SendRemoveSpellFromBar(Pair.Value[I],Pair.Key);
                                for(int32 I=Same;I<Desired.Num();++I)Session->SendAddSpellToBar(Desired[I],I,Pair.Key);
                            }
                            Ok=true;
                        }
                    }
                }
            }
            else
            {
                auto Tabs=MakeShared<FJsonObject>();
                for(int32 Index=0;Index<8;++Index)
                {
                    TArray<TSharedPtr<FJsonValue>> Spells;
                    for(const int32 Id:Session->GetSpellBar(Index))
                    {
                        if(!Id)break;
                        Spells.Add(MakeShared<FJsonValueNumber>(Id));
                    }
                    Tabs->SetArrayField(FString::FromInt(Index+1),MoveTemp(Spells));
                }
                Reply->SetObjectField(TEXT("tabs"),Tabs);Ok=true;
            }
        }
        else if(Service==TEXT("inventory_counts") && Op==TEXT("count"))
        {
            const TArray<TSharedPtr<FJsonValue>>* Names=nullptr;
            TMap<FString,int64> Counts;
            if(!R->TryGetArrayField(TEXT("names"),Names) || Names->IsEmpty() || Names->Num()>16)
                Failure=TEXT("Expected 1 to 16 item names");
            else for(const auto& Value:*Names)
            {
                FString Name;
                if(!Value.IsValid() || Value->Type!=EJson::String || !Value->TryGetString(Name) || Name.TrimStartAndEnd().IsEmpty() || Name.Len()>128)
                { Failure=TEXT("Invalid item name"); break; }
                Counts.Add(Name,0);
            }
            auto Session=GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->GetSession();
            if(!Session)Failure=TEXT("Inventory unavailable");
            if(Failure.IsEmpty())
            {
                for(const auto& Pair:Session->GetWorldObjects())
                {
                    const auto& Item=Pair.Value;
                    if(!IsOwnedPluginItem(Item))continue;
                    for(auto& Count:Counts)
                        if(Item.Name.Contains(Count.Key,ESearchCase::IgnoreCase))
                            Count.Value+=FMath::Max(1,Item.StackSize);
                }
                auto Data=MakeShared<FJsonObject>();
                for(const auto& Count:Counts)Data->SetNumberField(Count.Key,double(Count.Value));
                Reply->SetObjectField(TEXT("data"),Data);
                Ok=true;
            }
        }
        else if(Service==TEXT("content"))Ok=ContentService(P,R,Reply,Failure);
        else if(Service==TEXT("sound"))Ok=SoundService(P,R,Reply,Failure);
        else if(Service==TEXT("profiles"))
        {
            const FString Group=S(R,TEXT("group"),TEXT("Default"));
            if(!IsValidPluginStorageName(Group)||(Op!=TEXT("list")&&!IsValidPluginStorageName(Key)))Failure=TEXT("Profile group/name must use letters, digits, _ or - (1-64 characters)");
            else
            {
                const FString Root=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library")/Group,Path=Root/(Key+TEXT(".json"));
                if(Op==TEXT("list"))
                {TArray<FString> Files;IFileManager::Get().FindFiles(Files,*(Root/TEXT("*.json")),true,false);Files.Sort();TArray<TSharedPtr<FJsonValue>> Names;for(const auto& F:Files){Names.Add(MakeShared<FJsonValueString>(FPaths::GetBaseFilename(F)));if(Names.Num()>=256)break;}Reply->SetArrayField(TEXT("names"),Names);
                    if(IsValidPluginStorageName(Key))Reply->SetBoolField(TEXT("exists"),IFileManager::Get().FileExists(*Path));
                    Ok=true;}
                else if(Op==TEXT("save"))
                {const TSharedPtr<FJsonObject>* Data=nullptr;auto Saved=R->TryGetObjectField(TEXT("data"),Data)?*Data:P.Profile;Ok=ValidatePublicProfile(Saved)&&Write(Path,Saved);}
                else if(Op==TEXT("read")||Op==TEXT("load"))
                {TSharedPtr<FJsonObject> Data;Ok=Read(Path,Data)&&ValidatePublicProfile(Data);if(Ok){if(Op==TEXT("read")){const FString Field=S(R,TEXT("field"));if(Field.IsEmpty())Reply->SetObjectField(TEXT("data"),Data);else if(auto Value=Data->TryGetField(Field))Reply->SetField(TEXT("data"),Value);else Ok=false;}else{Ok=SaveProfile(P.Id,Key,Encode(Data),false);if(Ok){Reply->SetStringField(TEXT("profile_name"),Key);P.ResumeMetaPending=true;if(P.IsPolicy()){RuntimeRoute.Reset();RouteRebuiltAt=0;}}}}}
                else if(Op==TEXT("delete"))
                {const FString Archive=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Deleted")/Group;IFileManager::Get().MakeDirectory(*Archive,true);Ok=IFileManager::Get().Move(*(Archive/(Key+TEXT("_")+FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".json"))),*Path,false,true);}
                else Failure=TEXT("Unknown profile operation");
            }
        }
        else if(Service==TEXT("import"))
        {
            if(Op==TEXT("active_loot_rules"))
            {
                const auto UCM=Find(TEXT("ucm"));
                if(!UCM || !UCM->Profile.IsValid())Failure=TEXT("UCM loot profile unavailable");
                else
                {
                    const TArray<TSharedPtr<FJsonValue>>* Rules=nullptr;
                    UCM->Profile->TryGetArrayField(TEXT("loot_rules"),Rules);
                    auto Data=MakeShared<FJsonObject>();
                    TArray<TSharedPtr<FJsonValue>> Page;
                    const int32 Total=Rules ? Rules->Num() : 0;
                    // Editors can mutate nested conditions without replacing the profile root.
                    auto RuleSet=MakeShared<FJsonObject>();
                    if(Rules)RuleSet->SetArrayField(TEXT("loot_rules"),*Rules);
                    const FString SerializedRules=Encode(RuleSet);
                    const FString Revision=FMD5::HashBytes(reinterpret_cast<const uint8*>(*SerializedRules),SerializedRules.Len()*sizeof(TCHAR));
                    const FString RequestedRevision=S(R,TEXT("revision"));
                    const double Offset=R->HasField(TEXT("offset")) ? N(R,TEXT("offset"),-1) : 0;
                    if(!FMath::IsFinite(Offset) || Offset<0 || Offset>Total || Offset!=int32(Offset))
                        Failure=TEXT("Invalid loot rule offset");
                    else if((Offset>0 || !RequestedRevision.IsEmpty()) && RequestedRevision!=Revision)
                        Failure=TEXT("Active loot rules changed; restart from offset zero");
                    else
                    {
                        for(int32 Index=int32(Offset);Index<FMath::Min(Total,int32(Offset)+8);++Index)
                            Page.Add((*Rules)[Index]);
                        Data->SetArrayField(TEXT("loot_rules"),Page);
                        Data->SetStringField(TEXT("revision"),Revision);
                        Data->SetNumberField(TEXT("offset"),Offset);
                        Data->SetNumberField(TEXT("total"),Total);
                        Reply->SetObjectField(TEXT("data"),Data);
                        Ok=true;
                    }
                }
            }
            else if(Op==TEXT("translate_route"))
            {
                const double From=N(R,TEXT("from"),-1),To=N(R,TEXT("to"),-1);
                bool Force=false;int32 Records=0;
                if(!P.Companion||From<0||From>MAX_uint32||From!=FMath::FloorToDouble(From)
                    ||To<0||To>MAX_uint32||To!=FMath::FloorToDouble(To)||!R->TryGetBoolField(TEXT("force"),Force))
                    Failure=TEXT("Invalid route translation");
                else if(ACETranslateRoute::Save(GetProfileFolder(),Key,S(R,TEXT("output")),uint32(From),uint32(To),Force,Records,Failure))
                {
                    Reply->SetNumberField(TEXT("records"),Records);
                    Reply->SetStringField(TEXT("file"),S(R,TEXT("output")));Ok=true;
                }
            }
            else if(Op==TEXT("vendor_stock_page"))
            {
                auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                auto Session=Client->GetSession();
                const int32 Vendor=Client->GetOpenVendorGuid();
                const double Offset=N(R,TEXT("offset"),-1);
                if(!P.Companion || !P.Permissions.Contains(TEXT("data")) || !P.Permissions.Contains(TEXT("inventory"))
                    || !Session || !Vendor || N(R,TEXT("vendor"))!=uint32(Vendor))
                    Failure=TEXT("Merchant changed");
                else if(!FMath::IsFinite(Offset) || Offset<0 || Offset>Session->GetVendorMerchandise().Num() || Offset!=int32(Offset))
                    Failure=TEXT("Invalid merchant stock offset");
                else
                {
                    const auto& Items=Session->GetVendorMerchandise();
                    auto Data=MakeShared<FJsonObject>();TArray<TSharedPtr<FJsonValue>> Page;
                    for(int32 I=int32(Offset);I<FMath::Min(Items.Num(),int32(Offset)+16);++I)
                    {
                        const auto& Item=Items[I];
                        auto Row=PluginItemSnapshot(Item)->AsObject();
                        Row->SetNumberField(TEXT("limit"),ACEInventoryRules::VendorPurchaseLimit(Item));
                        Row->SetNumberField(TEXT("price"),ACEVendorPricing::VendorSellCost(Item,1,Session->GetVendorSellRate()));
                        Row->SetBoolField(TEXT("trade_note"),Item.ItemType==ACEItemType::PromissoryNote);
                        Page.Add(MakeShared<FJsonValueObject>(Row));
                    }
                    Data->SetNumberField(TEXT("vendor"),uint32(Vendor));Data->SetNumberField(TEXT("offset"),Offset);
                    Data->SetNumberField(TEXT("total"),Items.Num());Data->SetArrayField(TEXT("stock"),Page);
                    Reply->SetObjectField(TEXT("data"),Data);Ok=true;
                }
            }
            else if(Op==TEXT("equipment_list"))
            {
                const auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                const auto Session=Client->GetSession();
                const FString Server=Client->GetServerName(),Character=Session?Session->GetPlayerName():FString();
                auto Safe=[](const FString& V){return !V.IsEmpty() && V!=TEXT(".") && V!=TEXT("..") && FPaths::MakeValidFileName(V)==V;};
                if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) || !Safe(Server) || !Safe(Character))
                    Failure=TEXT("Equipment profile listing requires an active character");
                else
                {
                    const FString Root=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/r_equip");
                    const FString Personal=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/equipment/worlds")/Server/TEXT("characters")/Character;
                    const FString World=Root/TEXT("worlds")/Server;
                    TArray<TSharedPtr<FJsonValue>> Rows;
                    TSet<FString> Visible;
                    auto Append=[&](const FString& Folder,const TCHAR* Scope)
                    {
                        TArray<FString> Names;
                        IFileManager::Get().FindFiles(Names,*(Folder/TEXT("*.utl")),true,false);
                        Names.Sort();
                        for(const FString& Name:Names)
                        {
                            if(!Key.IsEmpty() && !Name.MatchesWildcard(Key,ESearchCase::IgnoreCase))continue;
                            const FString ScopedName=FString(Scope)/Name.ToLower();
                            if(Visible.Contains(ScopedName))continue;
                            Visible.Add(ScopedName);
                            auto Row=MakeShared<FJsonObject>();
                            Row->SetStringField(TEXT("name"),Name);
                            Row->SetStringField(TEXT("scope"),Scope);
                            Rows.Add(MakeShared<FJsonValueObject>(Row));
                        }
                    };
                    Append(Personal,TEXT("character"));
                    Append(World/TEXT("characters")/Character,TEXT("character"));
                    Append(World/TEXT("shared"),TEXT("server"));
                    Append(Root/TEXT("shared"),TEXT("shared"));
                    Reply->SetArrayField(TEXT("files"),Rows);Ok=true;
                }
            }
            else if(Op==TEXT("equipment_profile"))
            {
                const auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                const auto Session=Client->GetSession();
                const FString Server=Client->GetServerName(),Character=Session?Session->GetPlayerName():FString();
                auto Segment=[](const FString& Value)
                {
                    return !Value.IsEmpty() && Value.Len()<=128 && Value!=TEXT(".") && Value!=TEXT("..") &&
                        FPaths::MakeValidFileName(Value)==Value && FPaths::GetCleanFilename(Value)==Value;
                };
                if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) || !Segment(Server) || !Segment(Character) ||
                    !Segment(Key) || !Key.EndsWith(TEXT(".utl")))
                    Failure=TEXT("Equipment profile lookup requires a character and a local .utl filename");
                else
                {
                    const FString Root=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/r_equip");
                    const FString Personal=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/equipment/worlds")/Server/TEXT("characters")/Character;
                    const TArray<FString> Folders={Personal,Root/TEXT("worlds")/Server/TEXT("characters")/Character,
                        Root/TEXT("worlds")/Server/TEXT("shared"),Root/TEXT("shared")};
                    FString Selected;
                    for(const FString& Name:TArray<FString>{Key,TEXT("default.utl")})
                    {
                        for(const FString& Folder:Folders)
                            if(FPaths::FileExists(Folder/Name)){Selected=Folder/Name;break;}
                        if(!Selected.IsEmpty())break;
                    }
                    if(Selected.IsEmpty())Failure=TEXT("No matching equipment profile or default.utl");
                    else
                    {
                        TArray<FString> Issues;
                        const auto Converted=ConvertSessionProfile(Selected,Issues);
                        Ok=Converted.IsValid() && Issues.IsEmpty();
                        if(Ok){Reply->SetObjectField(TEXT("data"),Converted);Reply->SetStringField(TEXT("file"),FPaths::GetCleanFilename(Selected));}
                        else Failure=Issues.IsEmpty()?TEXT("Unable to convert equipment profile"):Issues[0];
                    }
                }
            }
            else if(Op==TEXT("convert") && S(R,TEXT("source"))==TEXT("itemgiver"))
            {
                const auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                const auto Session=Client->GetSession();
                const FString Server=Client->GetServerName(), Character=Session?Session->GetPlayerName():FString();
                const auto ValidSegment=[](const FString& V){return !V.IsEmpty() && V.Len()<=128 && V!=TEXT(".") && V!=TEXT("..") && FPaths::MakeValidFileName(V)==V && FPaths::GetCleanFilename(V)==V;};
                if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) ||
                    !ValidSegment(Key) || !Key.EndsWith(TEXT(".utl")))
                    Failure=TEXT("ItemGiver requires an inventory companion and a local .utl filename");
                else
                {
                    const FString Root=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/r_itemgiver");
                    TArray<FString> Folders;
                    if(ValidSegment(Server))
                    {
                        const FString World=Root/TEXT("worlds")/Server;
                        if(ValidSegment(Character)) Folders.Add(World/TEXT("characters")/Character);
                        Folders.Add(World/TEXT("shared"));
                    }
                    Folders.Add(Root/TEXT("shared"));
                    Folders.Add(GetProfileFolder());
                    for(const FString& Folder:Folders)
                    {
                        const FString Path=Folder/Key;
                        if(!IFileManager::Get().FileExists(*Path)) continue;
                        TArray<FString> Issues;
                        const auto Converted=ConvertSessionProfile(Path,Issues);
                        Ok=Converted.IsValid() && Issues.IsEmpty();
                        if(Ok) Reply->SetObjectField(TEXT("data"),Converted);
                        else Failure=Issues.IsEmpty()?TEXT("Could not convert ItemGiver profile"):Issues[0];
                        break;
                    }
                    if(!Ok && Failure.IsEmpty()) Failure=TEXT("ItemGiver profile not found: ")+Key;
                }
            }
            else if(Op==TEXT("autotrade") || Op==TEXT("autovendor"))
            {
                const auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                auto Session=C->GetSession();
                auto Segment=[](const FString& V)
                {return !V.IsEmpty() && V.Len()<=128 && V!=TEXT(".") && V!=TEXT("..") && FPaths::MakeValidFileName(V)==V;};
                const FString Server=C->GetServerName(),Character=Session?Session->GetPlayerName():FString();
                const bool ForVendor=Op==TEXT("autovendor");
                const FString Tool=ForVendor?TEXT("AutoVendor"):TEXT("AutoTrade");
                const bool Active=ForVendor?(C->GetOpenVendorGuid()!=0 && N(R,TEXT("vendor"))==uint32(C->GetOpenVendorGuid())):C->GetTradePartnerGuid()!=0;
                if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) || !Active ||
                    !Segment(Key) || !Key.EndsWith(TEXT(".utl")) || !Segment(Server) || !Segment(Character))
                    Failure=Tool+TEXT(" requires an active interaction and a local .utl profile name");
                else
                {
                    const FString Root=UserDirectory()/TEXT("Profiles")/P.Id/(ForVendor?TEXT("Library/r_vendor"):TEXT("Library/r_trade"));
                    const TArray<FString> Folders={Root/TEXT("worlds")/Server/TEXT("characters")/Character,
                        Root/TEXT("worlds")/Server/TEXT("shared"),Root/TEXT("shared")};
                    FString Selected;
                    for(const FString& Name:TArray<FString>{Key,TEXT("default.utl")})
                    {
                        for(const auto& Folder:Folders)if(IFileManager::Get().FileExists(*(Folder/Name))){Selected=Folder/Name;break;}
                        if(Selected.IsEmpty() && !ForVendor)
                            for(const auto& Known:GetProfileFiles(TEXT("utl")))if(Known.Equals(Name,ESearchCase::IgnoreCase)){Selected=GetProfileFolder()/Known;break;}
                        if(!Selected.IsEmpty())break;
                    }
                    if(Selected.IsEmpty())Failure=TEXT("No matching ")+Tool+TEXT(" .utl profile or default.utl");
                    else
                    {
                        TArray<FString> Issues;
                        const auto Converted=ConvertSessionProfile(Selected,Issues);
                        Ok=Converted.IsValid() && Issues.IsEmpty();
                        if(Ok){Reply->SetObjectField(TEXT("data"),Converted);Reply->SetStringField(TEXT("file"),FPaths::GetCleanFilename(Selected));}
                        else Failure=Issues.IsEmpty()?TEXT("Unable to convert AutoTrade profile"):Issues[0];
                    }
                }
            }
            else if(Op==TEXT("list"))
            {TArray<TSharedPtr<FJsonValue>> Names;for(const TCHAR* Ext:{TEXT("nav"),TEXT("utl"),TEXT("met"),TEXT("usd")}){for(const auto& F:GetProfileFiles(Ext)){if(Names.Num()>=256)break;Names.Add(MakeShared<FJsonValueString>(F));}if(Names.Num()>=256)break;}Reply->SetArrayField(TEXT("files"),Names);Ok=true;}
            else if((Op==TEXT("convert")||Op==TEXT("inspect")||Op==TEXT("activate"))&&Key==FPaths::GetCleanFilename(Key)&&GetProfileFiles(FPaths::GetExtension(Key).ToLower()).Contains(Key))
            {
                TArray<FString> Issues;TSharedPtr<FJsonObject> Converted;
                if(Op==TEXT("inspect")){FString Text;const FString Path=GetProfileFolder()/Key;if(IFileManager::Get().FileSize(*Path)>8*1024*1024)Failure=TEXT("Import exceeds 8 MiB");else if(FFileHelper::LoadFileToString(Text,*Path))Converted=ACEVTProfile::Read(Text,FPaths::GetExtension(Key).ToLower(),Failure);}
                else Converted=ConvertSessionProfile(GetProfileFolder()/Key,Issues);
                TArray<TSharedPtr<FJsonValue>> Messages;for(const auto& Issue:Issues)Messages.Add(MakeShared<FJsonValueString>(Issue));Reply->SetArrayField(TEXT("issues"),Messages);
                Ok=Converted.IsValid()&&Issues.IsEmpty();
                if(Op==TEXT("activate"))
                {
                    const FString Destination=S(R,TEXT("profile_name"));
                    if(!IsValidPluginStorageName(Destination)){Ok=false;Failure=TEXT("Activate requires a safe profile_name");}
                    else if(Ok)
                    {
                        auto Updated=MakeShared<FJsonObject>(*P.Profile);for(const auto& Pair:Converted->Values)Updated->SetField(Pair.Key,Pair.Value);
                        Ok=SaveProfile(P.Id,Destination,Encode(Updated),false);
                        if(Ok){Reply->SetStringField(TEXT("profile_name"),Destination);P.ResumeMetaPending=true;if(P.IsPolicy()){RuntimeRoute.Reset();RouteRebuiltAt=0;}}
                        else Failure=Notice;
                    }
                }
                else if(Converted)Reply->SetObjectField(TEXT("data"),Converted);
            }
            else if(Op==TEXT("equipment_create"))
            {
                const auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                const auto Session=Client->GetSession();
                const FString Server=Client->GetServerName(),Character=Session?Session->GetPlayerName():FString();
                auto Safe=[](const FString& V){return !V.IsEmpty() && V.Len()<=128 && V!=TEXT(".") && V!=TEXT("..") && FPaths::MakeValidFileName(V)==V && FPaths::GetCleanFilename(V)==V;};
                const TSharedPtr<FJsonObject>* Document=nullptr;
                if(!P.Companion || !P.Permissions.Contains(TEXT("inventory")) || !Safe(Server) || !Safe(Character) ||
                    !Safe(Key) || !Key.EndsWith(TEXT(".utl")) || !R->TryGetObjectField(TEXT("data"),Document))
                    Failure=TEXT("Equipment profile creation requires a character, filename and loot document");
                else
                {
                    const FString Text=ACEVTProfile::WriteLoot(*Document,Failure);
                    if(Failure.IsEmpty())
                    {
                        const FString Folder=UserDirectory()/TEXT("Profiles")/P.Id/TEXT("Library/equipment/worlds")/Server/TEXT("characters")/Character;
                        const FString Destination=Folder/Key;
                        const FString Temporary=Folder/(FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".tmp"));
                        auto& Files=IFileManager::Get();
                        Ok=Files.MakeDirectory(*Folder,true) && FFileHelper::SaveStringToFile(Text,*Temporary,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
                            ACEPluginFilePublish::Publish(Temporary,Destination,true);
                        if(Ok)Reply->SetStringField(TEXT("file"),Key);
                        else {Files.Delete(*Temporary,false);Failure=TEXT("Could not save character equipment profile");}
                    }
                }
            }
            else if(Op==TEXT("export_loot")&&IsValidPluginStorageName(Key))
            {
                const TSharedPtr<FJsonObject>* Document=nullptr;
                if(R->TryGetObjectField(TEXT("data"),Document))
                {
                    const FString Text=ACEVTProfile::WriteLoot(*Document,Failure),Root=UserDirectory()/TEXT("Exports")/P.Id;
                    FString Filename=Key+TEXT(".utl");if(IFileManager::Get().FileExists(*(Root/Filename)))Filename=Key+TEXT("_")+FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".utl");
                    IFileManager::Get().MakeDirectory(*Root,true);Ok=Failure.IsEmpty()&&FFileHelper::SaveStringToFile(Text,*(Root/Filename),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
                    if(Ok)Reply->SetStringField(TEXT("file"),Filename);
                }
            }
            else Failure=TEXT("Choose a supported file in the configured import folder");
        }
        else if(Service==TEXT("log"))
        {
            if(Op==TEXT("append_chat"))
            {
                const TArray<TSharedPtr<FJsonValue>>* Lines=nullptr;
                if(!P.Permissions.Contains(TEXT("chat")) || !P.Permissions.Contains(TEXT("state")))
                    Failure=TEXT("Chat file logging requires chat and state permissions");
                else if(P.StatePath.IsEmpty() || !P.Player || !P.VMSession.IsValid())
                    Failure=TEXT("Character log unavailable");
                else if(!R->TryGetArrayField(TEXT("lines"),Lines) || Lines->IsEmpty() || Lines->Num()>64)
                    Failure=TEXT("Expected one to 64 chat lines");
                else
                {
                    FString Batch;
                    for(const auto& Value:*Lines)
                    {
                        FString Line;
                        if(!Value.IsValid() || Value->Type!=EJson::String || !Value->TryGetString(Line)
                            || Line.IsEmpty() || Line.Len()>4096 || Line.Contains(TEXT("\r")) || Line.Contains(TEXT("\n"))
                            || Batch.Len()+Line.Len()+UE_ARRAY_COUNT(LINE_TERMINATOR)-1>65536)
                        {Failure=TEXT("Invalid chat log line or batch size");break;}
                        Batch+=Line;
                        Batch+=LINE_TERMINATOR;
                    }
                    if(Failure.IsEmpty())
                    {
                        const FString Directory=UserDirectory()/TEXT("Logs")/P.Id/FPaths::GetBaseFilename(P.StatePath);
                        Ok=IFileManager::Get().MakeDirectory(*Directory,true)
                            && FFileHelper::SaveStringToFile(Batch,*(Directory/TEXT("chat.txt")),
                                FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,&IFileManager::Get(),FILEWRITE_Append);
                        if(!Ok)Failure=TEXT("Could not append character chat log");
                    }
                }
            }
            else if(Op==TEXT("clear")){P.LogEntries.Reset();Ok=true;}
            else if(Op==TEXT("append"))
            {auto Line=MakeShared<FJsonObject>();Line->SetNumberField(TEXT("time"),FDateTime::UtcNow().ToUnixTimestamp());Line->SetStringField(TEXT("level"),S(R,TEXT("level"),TEXT("info")).Left(16));Line->SetStringField(TEXT("text"),S(R,TEXT("text")).Left(1024));if(P.LogEntries.Num()>=200)P.LogEntries.RemoveAt(0);P.LogEntries.Add(MakeShared<FJsonValueObject>(Line));Ok=true;}
        }
        else if(Service==TEXT("policy")&&P.IsPolicy()&&Op==TEXT("command"))
        {
            TArray<FString> Issues;auto Command=ACEVTProfile::CompileCommand(S(R,TEXT("text")),Issues);
            Ok=Command.IsValid()&&Issues.IsEmpty()&&UCMCommands.Num()<32;
            if(Ok)UCMCommands.Add(MakeShared<FJsonValueObject>(Command));else Failure=FString::Join(Issues,TEXT("; "));
        }
        else if(Service==TEXT("window"))
        {
            if(Op==TEXT("loot_editor_open")||Op==TEXT("loot_editor_status"))
            {
                auto Editor=Find(TEXT("looteditor"));
                if(!Editor||!Editor->Enabled)Failure=TEXT("Enable Loot Editor in the plugin manager.");
                else if(Op==TEXT("loot_editor_open"))
                {
                    Ok=OpenPluginWindow(TEXT("looteditor"));
                    if(!Ok)Failure=TEXT("Loot Editor window unavailable.");
                }
                else
                {
                    const FString Profile=UCMSectionName(TEXT("Loot"));
                    Reply->SetStringField(TEXT("profile"),Profile.IsEmpty()?TEXT("Untitled"):Profile);
                    Reply->SetBoolField(TEXT("open"),IsPluginWindowOpen(TEXT("looteditor")));
                    Ok=true;
                }
            }
            else if(Op==TEXT("show")||Op==TEXT("hide")||Op==TEXT("toggle"))
            {const bool Open=IsPluginWindowOpen(P.Id);if(Op==TEXT("toggle")||Open!=(Op==TEXT("show")))TogglePluginWindow(P.Id);Ok=true;}
        }
        else if(Service==TEXT("notice")&&Op==TEXT("show"))
        {
            const FString Text=S(R,TEXT("text"));
            if(!Text.IsEmpty()&&Text.Len()<=500&&!Text.Contains(TEXT("\n"))&&!Text.Contains(TEXT("\r")))
            {
                auto Rule=MakeShared<FJsonObject>();Rule->SetStringField(TEXT("id"),TEXT("notice"));Rule->SetStringField(TEXT("exact"),Text);
                Rule->SetStringField(TEXT("action"),TEXT("show"));
                if(R->HasField(TEXT("window")))Rule->SetField(TEXT("window"),R->TryGetField(TEXT("window")));
                if(R->HasField(TEXT("color")))Rule->SetField(TEXT("color"),R->TryGetField(TEXT("color")));
                TArray<FACEPluginChatFilter> Parsed;
                if(!ValidatePluginChatFilters({MakeShared<FJsonValueObject>(Rule)},Parsed,Failure))
                {Reply->SetBoolField(TEXT("ok"),false);Reply->SetStringField(TEXT("error"),Failure);QueuePluginEvent(P,Reply);continue;}
                // Display-only notification. Never use the server chat path or
                // the host's shared Notice string for plugin-owned messages.
                auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
                int32 DisplayType = ACEChatMessageType::Broadcast;
                double PaletteIndex;
                if (R->TryGetNumberField(TEXT("palette_index"), PaletteIndex) &&
                    PaletteIndex >= 0 && PaletteIndex <= ACEChatMessageType::Society && PaletteIndex == int32(PaletteIndex))
                    DisplayType = int32(PaletteIndex);
                TOptional<FACEPluginChatItemLink> ItemLink;
                const TSharedPtr<FJsonObject>* Link=nullptr;
                if(R->TryGetObjectField(TEXT("item_link"),Link) && P.Companion && P.Permissions.Contains(TEXT("data")))
                {
                    FACEPluginChatItemLink L;
                    const FString Prefix=S(*Link,TEXT("prefix"));
                    L.Scope=S(*Link,TEXT("scope"));L.Name=S(*Link,TEXT("name"));L.Guid=int32(uint32(N(*Link,TEXT("id"))));
                    L.WCID=int32(uint32(N(*Link,TEXT("wcid"))));L.Merchant=int32(uint32(N(*Link,TEXT("merchant"))));
                    L.Player=C->GetPlayerGuid();L.Server=C->GetServerName();L.Session=C->GetSession();
                    L.Notice=TEXT("[")+P.Name.Left(80)+TEXT("] ")+Text;L.Begin=L.Notice.Len()-Text.Len()+Prefix.Len();
                    if(!L.Name.IsEmpty() && Text.StartsWith(Prefix+L.Name,ESearchCase::CaseSensitive) && C->ResolveChatItemLink(L))ItemLink=MoveTemp(L);
                }
                C->ReceiveChatMessage(TEXT("[")+P.Name.Left(80)+TEXT("] ")+Text,TEXT(""),DisplayType,ACEChatMessageType::Plugin,
                    R->HasField(TEXT("window"))?Parsed[0].Windows:0,Parsed[0].Color,ItemLink);
                Ok=true;
            }
            else Failure=TEXT("A local notice requires one line, 1-500 characters");
        }
        else if(Service==TEXT("chat") && (Op==TEXT("professor_tell") || Op==TEXT("professor_confirm") || Op==TEXT("professor_cancel")))
        {
            auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
            const auto Session=C->GetSession();
            const int64 Token=int64(N(R,TEXT("transaction")));
            const int32 Target=int32(uint32(N(R,TEXT("target"))));
            const bool Current=P.ProfessorSession.Pin()==Session && P.ProfessorPlayer==C->GetPlayerGuid() && P.ProfessorToken==Token && P.ProfessorTarget==Target;
            if(!P.Permissions.Contains(TEXT("commands")) || !P.Enabled || !P.Running || !P.Companion ||
                !Session || C->GetSessionState()!=EACESessionState::InWorld || Session!=P.VMSession.Pin() || P.Player!=C->GetPlayerGuid())
                Failure=TEXT("Professor command requires an active authorized character");
            else if(Op==TEXT("professor_cancel"))
            {
                if(Current){P.ProfessorSession.Reset();P.ProfessorUntil=0;}
                Ok=true;
            }
            else
            {
                const auto* Npc=Session->GetWorldObjects().Find(Target);
                const auto* Self=Session->GetWorldObjects().Find(P.Player);
                const FString School=S(R,TEXT("school")),Level=S(R,TEXT("level"));
                const bool ValidSchool=School==TEXT("Creature") || School==TEXT("Item") || School==TEXT("Life") || School==TEXT("War") || School==TEXT("Void");
                if(!Npc || !Self || Token<=0 || !ValidSchool || Level.Len()>1 || (!Level.IsEmpty() && !FChar::IsDigit(Level[0])) ||
                    Npc->Name!=TEXT("Professor of ")+School+TEXT(" Magic") || !Npc->IsSelectableWorldObject() || ACEVTObjectClass::Classify(*Npc)!=37 ||
                    !Self->Position.IsValid() || !Npc->Position.IsValid() || ((uint32(Self->Position.CellId)>>16)!=(uint32(Npc->Position.CellId)>>16) &&
                    ((uint32(Self->Position.CellId)&65535)>=256 || (uint32(Npc->Position.CellId)&65535)>=256)) ||
                    FVector::DistSquared(Self->Position.ToUnrealLocation(),Npc->Position.ToUnrealLocation())>FMath::Square(24000.))
                    Failure=TEXT("Selected professor is unavailable");
                else if(Op==TEXT("professor_tell"))
                {
                    if(Now<P.NextCommand || !Session->GetConfirmations().IsEmpty())Failure=TEXT("Waiting for the current interaction");
                    else
                    {
                        P.ProfessorSession=Session;P.ProfessorPlayer=P.Player;P.ProfessorTarget=Target;P.ProfessorToken=Token;P.ProfessorUntil=Now+30;
                        P.NextCommand=Now+1;C->SendTalkDirect(Target,TEXT("level ")+Level);Ok=true;
                    }
                }
                else if(Current && Now<P.ProfessorUntil)
                {
                    const uint32 Context=uint32(N(R,TEXT("context")));
                    const auto* D=Session->GetConfirmations().FindByPredicate([&](const FACEConfirmation& V)
                        {return V.Type==7 && V.Context==Context && V.Prompt.StartsWith(TEXT("I can teach you"),ESearchCase::CaseSensitive);});
                    if(D && Session->RespondToConfirmation(7,Context,true)){P.ProfessorUntil=0;Ok=true;}
                }
                if(!Ok && Failure.IsEmpty())Failure=TEXT("No current teaching confirmation");
            }
        }

        else if(Service==TEXT("chat")&&Op==TEXT("send"))
        {
            auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();const FString Text=S(R,TEXT("text")),Recipient=S(R,TEXT("recipient"));
            if(!Text.IsEmpty()&&Text.Len()<=500&&!Text.Contains(TEXT("\n"))&&!Text.Contains(TEXT("\r"))&&Recipient.Len()<=80&&!Recipient.Contains(TEXT("\n"))&&!Recipient.Contains(TEXT("\r"))&&Now>=P.NextCommand)
            {P.NextCommand=Now+1;if(!Recipient.IsEmpty())C->SendTell(Recipient,Text);else if(N(R,TEXT("channel"))==2048)C->SendChatChannel(2048,Text);else if(auto Session=C->GetSession())Session->SendTalk(Text);Ok=true;}
            else Failure=TEXT("Chat requires one line, 1-500 characters, at most one send per second");
        }
        else if(Service==TEXT("waypoint"))
        {
            if(Op==TEXT("set_arrow_visible"))
            {
                bool Visible=false;
                Ok=R->TryGetBoolField(TEXT("visible"),Visible)&&SetWaypointOption(TEXT("arrow"),Visible);
            }
            else if(Op==TEXT("clear")){ClearWaypoint();Ok=true;}
            else if(Op==TEXT("set")){Ok=SetWaypoint(S(R,TEXT("coordinates")),true);}
        }
        else if(Service==TEXT("route") && Op==TEXT("set_preview_visible"))
        {
            const auto Policy=PolicyPlugin();
            bool Visible=false;
            if(!Policy || Policy->Id!=TEXT("ucm") || !Policy->Enabled || !Policy->Profile)
                Failure=TEXT("UCM route preview unavailable");
            else if(!R->HasTypedField<EJson::Boolean>(TEXT("visible")) || !R->TryGetBoolField(TEXT("visible"),Visible))
                Failure=TEXT("Route preview visibility must be boolean");
            else
            {
                bool Previous=true;
                Policy->Profile->TryGetBoolField(TEXT("route_preview"),Previous);
                Ok=Previous==Visible;
                if(!Ok)
                {
                    auto Candidate=MakeShared<FJsonObject>(*Policy->Profile);
                    Candidate->SetBoolField(TEXT("route_preview"),Visible);
                    Ok=SaveProfileData(Policy->Id,Policy->ProfileName,Candidate,false);
                    if(Ok)RouteRebuiltAt=0;
                    else Failure=Notice;
                }
            }
        }
        else if(Service==TEXT("route")&&!P.Companion)
        {
            if(Op==TEXT("record"))
            {
                auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();FACEPosition Pos=C->GetPlayerPosition();
                if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController()))PC->TryGetLocallyPredictedPosition(Pos);
                const TArray<TSharedPtr<FJsonValue>>* Current=nullptr;TArray<TSharedPtr<FJsonValue>> Points;if(P.Profile->TryGetArrayField(TEXT("route"),Current))Points=*Current;
                const FString Kind=S(R,TEXT("kind"),TEXT("walk"));
                if(Pos.IsValid()&&Points.Num()<2048&&TArray<FString>{TEXT("walk"),TEXT("jump"),TEXT("pause"),TEXT("use"),TEXT("portal")}.Contains(Kind))
                {
                    auto Point=MakeShared<FJsonObject>();Point->SetNumberField(TEXT("cell"),uint32(Pos.CellId));Point->SetNumberField(TEXT("x"),Pos.Location.X);Point->SetNumberField(TEXT("y"),Pos.Location.Y);Point->SetNumberField(TEXT("z"),Pos.Location.Z);Point->SetStringField(TEXT("kind"),Kind);
                    Point->SetNumberField(TEXT("charge"),FMath::Clamp(N(R,TEXT("charge"),.5),0.,1.));Point->SetNumberField(TEXT("seconds"),FMath::Clamp(N(R,TEXT("seconds"),5),0.,3600.));
                    if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController()))Point->SetNumberField(TEXT("heading"),PC->GetPawn()?PC->GetPawn()->GetActorRotation().Yaw:0);
                    FACEWorldObject Target;const bool Use=Kind==TEXT("use")||Kind==TEXT("portal");
                    if(!Use||(C->GetWorldObject(C->GetSelectedObject().Guid,Target)&&Target.IsSelectableWorldObject()))
                    {
                        if(Use){Point->SetStringField(TEXT("object_name"),Target.Name);Point->SetNumberField(TEXT("wcid"),Target.WeenieClassId);}
                        Points.Add(MakeShared<FJsonValueObject>(Point));P.Profile->SetArrayField(TEXT("route"),Points);RuntimeRoute.Reset();RouteRebuiltAt=0;Ok=true;Reply->SetObjectField(TEXT("point"),Point);
                    }
                }
            }
        }
        else if(Service==TEXT("force_buff")&&P.IsPolicy())
        {if(Op==TEXT("start")){ForceBuffRequest=++ForceBuffSerial;bForceBuffOnly=B(R,TEXT("only"),false);Ok=true;}else if(Op==TEXT("cancel")){const bool Only=bForceBuffOnly;ForceBuffRequest=0;bForceBuffOnly=false;if(Only)Stop(P.Id,TEXT("Force Buff cancelled"),true);Ok=true;}}
        else Failure=TEXT("Unknown or unavailable service");
        if(!Ok&&Failure.IsEmpty())Failure=TEXT("Request failed; data/file may be missing, invalid, or too large");
        Reply->SetBoolField(TEXT("ok"),Ok);Reply->SetStringField(TEXT("error"),Failure);
        // Never allow imported files or profile libraries to exhaust a VM on its next callback.
        if(FTCHARToUTF8(*Encode(Reply)).Length()>256*1024){Reply->RemoveField(TEXT("data"));Reply->SetBoolField(TEXT("ok"),false);Reply->SetStringField(TEXT("error"),TEXT("Result exceeds 256 KiB; split the profile"));}
        QueuePluginEvent(P,Reply);
    }
    return true;
}
