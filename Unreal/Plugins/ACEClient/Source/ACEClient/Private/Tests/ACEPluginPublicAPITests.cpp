#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "ACETestDatDirectory.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Interfaces/IPluginManager.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginCatalog.h"
#include "Mods/ACEPluginVM.h"
#include "Mods/ACEVTProfile.h"
#include "Mods/ACEPluginPresentation.h"
#include "Mods/ACEPluginDesktop.h"
#include "Mods/ACEPluginStyle.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/SOverlay.h"
#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACEUICanvasWidget.h"
#include "UI/ACEUIResourceResolver.h"
#include "Blueprint/WidgetTree.h"
#include "Components/ScrollBox.h"
#include "ACEDatSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACESession.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Slate/WidgetRenderer.h"
#include "ImageUtils.h"
#include "RenderingThread.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"

namespace
{
    TSharedPtr<FJsonObject> ParseAPI(const TCHAR* Text)
    {TSharedPtr<FJsonObject> O;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O);return O;}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUtilityBeltBundleTest,"ACE.Plugins.UtilityBeltBundle",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::ProductFilter)
bool FACEUtilityBeltBundleTest::RunTest(const FString&)
{
    FString Path;
    if(!FParse::Value(FCommandLine::Get(),TEXT("UtilityBeltScript="),Path))
    {
        AddInfo(TEXT("External UtilityBelt bundle test skipped. Supply -UtilityBeltScript=<main.lua> to run it."));
        return true;
    }
    FString Source,Error;
    if(!TestTrue(TEXT("Read supplied UtilityBelt bundle"),FFileHelper::LoadFileToString(Source,*Path)))return false;
    FACEPluginVM VM;
    if(!VM.Load(Source,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    auto Snapshot=ParseAPI(TEXT(R"({"time":10,"unix_time":1700000000,"player":42,"server":"Fixture","character_name":"Fixture","state":{"ub_settings":{}}})"));
    Snapshot->SetArrayField(TEXT("inventory"), {
        MakeShared<FJsonValueObject>(ParseAPI(TEXT(R"({"id":83,"name":"Pyreal Scarab","max_stack":100,"count":7})"))),
        MakeShared<FJsonValueObject>(ParseAPI(TEXT(R"({"id":84,"name":"Copper Scarab","count":1})")))
    });
    Snapshot->SetNumberField(TEXT("selected"), 82);
    Snapshot->SetObjectField(TEXT("selection"), ParseAPI(TEXT(R"({"id":82,"int_properties":{"4":12}})")));
    auto Event=MakeShared<FJsonObject>();
    Event->SetStringField(TEXT("type"),TEXT("command"));
    Event->SetStringField(TEXT("text"),TEXT("/ub mexec $d=dictcreate[key,7];listcreate[getregexmatch[`ab12ab34`,`ab([0-9]+)`],getregexmatch[`abc`,`XYZ`],dictgetitem[$d,key],getitemcountininventorybynamerx[`^(pyreal|copper) scarab$`],wobjectgetintprop[wobjectgetselection[],4.5],enlightenmentmaterials[148,152]]"));
    Snapshot->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Event)});
    auto Profile=MakeShared<FJsonObject>();
    bool bExpressionPassed=false;
    for(int Tick=0;Tick<8;++Tick)
    {
        TSharedPtr<FJsonObject> Output;
        if(!VM.Step(Snapshot,Profile,Output,Error)){AddError(Error);return false;}
        Snapshot->SetArrayField(TEXT("events"),{});
        if(bExpressionPassed && Output && Output->HasField(TEXT("action")) && Output->GetStringField(TEXT("action"))==TEXT("command")
            && Output->GetStringField(TEXT("text"))==TEXT("/acueucm opt set EnableCombat false"))return true;
        const TArray<TSharedPtr<FJsonValue>>* Requests=nullptr;
        if(Output && Output->TryGetArrayField(TEXT("requests"),Requests))
            for(const auto& Request:*Requests)
            {
                const auto Row=Request->AsObject();
                FString Service,Text;
                if(Row && Row->TryGetStringField(TEXT("service"),Service) && Service==TEXT("notice")
                    && Row->TryGetStringField(TEXT("text"),Text) && Text.Contains(TEXT("[List] [ab12, 0, 7, 8, 12, 289]")))
                {
                    bExpressionPassed=true;
                    Event->SetStringField(TEXT("text"),TEXT("/ub mexec vtsetsetting[EnableCombat,`2`]"));
                    Snapshot->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Event)});
                }
            }
        Snapshot->SetNumberField(TEXT("time"),11+Tick);
    }
    AddError(bExpressionPassed ? TEXT("UtilityBelt did not emit the expected UCM settings command") : TEXT("UtilityBelt did not emit the expected /ub mexec result"));
    return false;
}
namespace
{
    // One carried, appraised item about as large as the rows PluginItemSnapshot builds.
    TSharedPtr<FJsonValue> StepCostItem(int32 Index)
    {
        auto J=MakeShared<FJsonObject>();
        J->SetNumberField(TEXT("id"),0x80001000u+Index);J->SetStringField(TEXT("name"),FString::Printf(TEXT("Covenant Breastplate of Testing %d"),Index));
        static const TCHAR* Numbers[]={TEXT("wcid"),TEXT("type"),TEXT("icon"),TEXT("icon_overlay"),TEXT("icon_underlay"),TEXT("ui_effects"),TEXT("object_class"),TEXT("material"),TEXT("value"),TEXT("count"),
            TEXT("max_stack"),TEXT("container"),TEXT("placement"),TEXT("spell"),TEXT("slots"),TEXT("burden"),TEXT("structure"),TEXT("max_structure"),TEXT("icon_effects"),TEXT("workmanship"),TEXT("ammo_type"),
            TEXT("equipped_slot"),TEXT("appraisal_received_at"),TEXT("damage_type"),TEXT("weapon_type"),TEXT("attack_type"),TEXT("slayer"),TEXT("slayer_mod"),TEXT("element_mod"),TEXT("boost_vital"),TEXT("boost"),
            TEXT("mana"),TEXT("max_mana"),TEXT("damage_rating"),TEXT("armor")};
        for(const TCHAR* Name:Numbers)J->SetNumberField(Name,Index*7+31);
        static const TCHAR* Flags[]={TEXT("auto_wield_left"),TEXT("retained"),TEXT("equipped"),TEXT("resource_available"),TEXT("mana_supply_available"),TEXT("salvage_tool_available"),TEXT("targeted"),
            TEXT("usable"),TEXT("healing_kit"),TEXT("identified"),TEXT("pet_device"),TEXT("mana_empty")};
        for(const TCHAR* Name:Flags)J->SetBoolField(Name,(Index&1)!=0);
        auto Map=[&](const TCHAR* Field,int32 Count,bool Text)
        {
            auto O=MakeShared<FJsonObject>();
            for(int32 Key=1;Key<=Count;++Key){if(Text)O->SetStringField(FString::FromInt(Key),TEXT("Inscribed by a test"));else O->SetNumberField(FString::FromInt(Key*3),Key+Index);}
            J->SetObjectField(Field,O);
        };
        Map(TEXT("int_properties"),24,false);Map(TEXT("float_properties"),8,false);Map(TEXT("bool_properties"),4,false);Map(TEXT("string_properties"),2,true);
        TArray<TSharedPtr<FJsonValue>> Ids,Names,Palettes;
        for(int32 Spell=0;Spell<5;++Spell){Ids.Add(MakeShared<FJsonValueNumber>(4000+Spell));Names.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("Legendary Test Ward %d"),Spell)));}
        for(int32 Palette=0;Palette<3;++Palette)Palettes.Add(MakeShared<FJsonValueNumber>(0x04001000+Palette));
        J->SetArrayField(TEXT("spell_ids"),Ids);J->SetArrayField(TEXT("spell_names"),Names);J->SetArrayField(TEXT("palettes"),Palettes);J->SetArrayField(TEXT("palette_colors"),Palettes);
        return MakeShared<FJsonValueObject>(J);
    }
    // The snapshot of an idle, well-stocked character: the big host-owned
    // tables are the same JSON values from step to step, as the client caches them.
    TSharedPtr<FJsonObject> StepCostSnapshot(int32 Items)
    {
        auto S=ParseAPI(TEXT(R"({"api":2,"time":10,"unix_time":1700000000,"player":42,"server":"Fixture","character_name":"Fixture","level":275,"state":{"ub_settings":{}},"events":[],"error":"","capabilities":{}})"));
        TArray<TSharedPtr<FJsonValue>> Inventory,Spells,Objects;
        for(int32 I=0;I<Items;++I)Inventory.Add(StepCostItem(I));
        for(int32 I=0;I<3000;++I)Spells.Add(MakeShared<FJsonValueNumber>(I+1));
        for(int32 I=0;I<60;++I)Objects.Add(MakeShared<FJsonValueObject>(ParseAPI(*FString::Printf(TEXT(R"({"id":%d,"name":"Olthoi Swarm Eviscerator","wcid":1234,"type":16,"object_class":5,"distance":12.5,"x":1,"y":2,"z":3,"cell":123456,"health":1,"selectable":true})"),5000+I))));
        S->SetArrayField(TEXT("inventory"),Inventory);S->SetArrayField(TEXT("known_spells"),Spells);S->SetArrayField(TEXT("objects"),Objects);
        auto Skills=MakeShared<FJsonObject>();
        for(int32 I=1;I<=54;++I)Skills->SetObjectField(FString::FromInt(I),ParseAPI(TEXT(R"({"base":400,"current":520,"training":3,"name":"Test Skill"})")));
        S->SetObjectField(TEXT("skills"),Skills);
        for(const TCHAR* Field:{TEXT("char_ints"),TEXT("char_quads"),TEXT("char_doubles"),TEXT("char_bools"),TEXT("char_dids"),TEXT("char_iids")})
        {auto O=MakeShared<FJsonObject>();for(int32 Key=1;Key<=120;++Key)O->SetNumberField(FString::FromInt(Key),Key*11);S->SetObjectField(Field,O);}
        return S;
    }
}
// Prints what one idle UtilityBelt step costs in each phase, for a character
// with a full inventory. Run with -UtilityBeltScript=<main.lua>.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUtilityBeltStepCostTest,"ACE.Plugins.UtilityBeltStepCost",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::ProductFilter)
bool FACEUtilityBeltStepCostTest::RunTest(const FString&)
{
    FString Path,Source,Error;
    if(!FParse::Value(FCommandLine::Get(),TEXT("UtilityBeltScript="),Path))
    {AddInfo(TEXT("UtilityBelt step cost skipped. Supply -UtilityBeltScript=<main.lua> to run it."));return true;}
    if(!TestTrue(TEXT("Read supplied UtilityBelt bundle"),FFileHelper::LoadFileToString(Source,*Path)))return false;
    double Fresh400=0,Reused400=0;
    for(int32 Items:{0,200,400})for(bool Reuse:{false,true})
    {
        FACEPluginVM VM;
        if(!VM.Load(Source,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
        auto Snapshot=StepCostSnapshot(Items);auto Profile=MakeShared<FJsonObject>();
        FACEPluginVM::FStepCosts Sum,Max;int32 Measured=0,UI=0;
        for(int32 Tick=0;Tick<70;++Tick)
        {
            TSharedPtr<FJsonObject> Output;Snapshot->SetNumberField(TEXT("time"),10+Tick);
            // Half way through one item changes, as after an appraisal: only that row is rebuilt.
            if(Tick==40&&Items){auto Rows=Snapshot->GetArrayField(TEXT("inventory"));Rows[0]=StepCostItem(9999);Snapshot->SetArrayField(TEXT("inventory"),Rows);}
            if(!VM.Step(Snapshot,Profile,Output,Error,Reuse)){AddError(Error);return false;}
            if(Tick<10)continue; // login work and first window build
            const auto& C=VM.GetLastStepCosts();++Measured;if(Output&&Output->HasField(TEXT("ui")))++UI;
            Sum.Inputs+=C.Inputs;Sum.Callback+=C.Callback;Sum.Output+=C.Output;
            Max.Inputs=FMath::Max(Max.Inputs,C.Inputs);Max.Callback=FMath::Max(Max.Callback,C.Callback);Max.Output=FMath::Max(Max.Output,C.Output);
        }
        if(Items==400)(Reuse?Reused400:Fresh400)=Sum.Inputs/Measured;
        UE_LOG(LogTemp,Display,TEXT("UB step cost, %d items, %s inventory tables, %d idle steps (%d with ui): inputs avg %.2f max %.2f ms; callback avg %.2f max %.2f ms; output avg %.2f max %.2f ms; Lua heap %.1f MiB"),
            Items,Reuse?TEXT("reused"):TEXT("fresh"),Measured,UI,Sum.Inputs/Measured*1000,Max.Inputs*1000,Sum.Callback/Measured*1000,Max.Callback*1000,Sum.Output/Measured*1000,Max.Output*1000,VM.GetMemoryUsage()/1048576.);
    }
    TestTrue(TEXT("An unchanged inventory is not marshalled again every step"),Reused400<Fresh400*.5);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginPublicAPITest,"ACE.Plugins.PublicAPI",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginPublicAPITest::RunTest(const FString&)
{
    {
        FACEPluginVM Decoder;
        FString DecodeError;
        TSharedPtr<FJsonObject> Decoded;
        auto Input=MakeShared<FJsonObject>();
        if(!Decoder.Load(TEXT("return function(s) return {meta_views=s.clear and {} or {{name='Craft',controls={}}},route_style={active=true}} end"),DecodeError)
            ||!Decoder.Step(Input,MakeShared<FJsonObject>(),Decoded,DecodeError)||!Decoded)
        {AddError(DecodeError);return false;}
        const TArray<TSharedPtr<FJsonValue>> *Views=nullptr,*Controls=nullptr;
        const TSharedPtr<FJsonObject>* Style=nullptr;
        if(!TestTrue(TEXT("Lua meta view with no controls survives decoding"),Decoded->TryGetArrayField(TEXT("meta_views"),Views)
            && Views->Num()==1 && (*Views)[0]->AsObject()->TryGetArrayField(TEXT("controls"),Controls)&&Controls->IsEmpty()))return false;
        TestTrue(TEXT("Lua route style reaches the host"),Decoded->TryGetObjectField(TEXT("route_style"),Style)&&(*Style)->GetBoolField(TEXT("active")));
        FACEPluginVM FullRegistry;
        const FString MaxViews=TEXT(R"(return function()
            local views={}
            for i=1,8 do
                local controls={}
                for j=1,64 do
                    controls[j]={name='button'..j,type='button',text=string.rep('x',256),visible=true,left=j,top=1,width=2,height=3}
                end
                views[i]={name='view'..i,title='Example',width=300,height=260,visible=true,controls=controls}
            end
            return {meta_views=views}
        end)");
        if(!FullRegistry.Load(MaxViews,DecodeError)||!FullRegistry.Step(Input,MakeShared<FJsonObject>(),Decoded,DecodeError)||!Decoded)
        {AddError(DecodeError);return false;}
        TestTrue(TEXT("All eight full retail windows survive Lua decoding"),Decoded->TryGetArrayField(TEXT("meta_views"),Views)&&Views->Num()==8
            && Views->Last()->AsObject()->TryGetArrayField(TEXT("controls"),Controls)&&Controls->Num()==64);
        Input->SetBoolField(TEXT("clear"),true);
        if(!Decoder.Step(Input,MakeShared<FJsonObject>(),Decoded,DecodeError)||!Decoded){AddError(DecodeError);return false;}
        TestTrue(TEXT("Closing last view yields an empty array"),Decoded->TryGetArrayField(TEXT("meta_views"),Views)&&Views->IsEmpty());
    }
    if(FParse::Param(FCommandLine::Get(),TEXT("UtilityBeltTabsOnly")))
    {
        FString Path,Source,Error;
        if(!FParse::Value(FCommandLine::Get(),TEXT("UtilityBeltScript="),Path) || !FFileHelper::LoadFileToString(Source,*Path))
        {AddError(TEXT("Supply a readable -UtilityBeltScript=<absolute main.lua>"));return false;}
        FACEPluginVM Bundle;
        if(!Bundle.Load(Source,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}

        // Event-only controls need no network session, world, DAT files or renderer.
        // ClickPluginRow resolves the actual controls in the last accepted panel.
        auto* Instance=NewObject<UGameInstance>(GEngine);
        auto* Host=NewObject<UACEPluginSubsystem>(Instance);
        auto Plugin=MakeShared<FACEClientPlugin>();Plugin->Id=TEXT("utilitybelt");Plugin->Api=2;
        Plugin->Enabled=true;Plugin->Running=true;Plugin->Companion=true;Plugin->Permissions.Add(TEXT("ui"));
        Host->Plugins.Add(Plugin);
        const auto Input=ParseAPI(TEXT(R"({"time":20,"unix_time":1700000000,"player":42,"character_name":"Tabs Fixture","server":"InfiniteLeaftide","character_events":true,"capabilities":{"chat_file_log":true,"chat_aliases":true},"state":{"ub_settings":{"ChatLogger":{"Rules":[{"Types":[3],"MessageFilter":""}]}}},"inventory":[],"objects":[]})"));
        TArray<TSharedPtr<FJsonValue>> Messages;
        for(int32 I=1;I<=12;++I)
        {
            auto M=MakeShared<FJsonObject>();M->SetNumberField(TEXT("serial"),I);M->SetNumberField(TEXT("chat_type"),3);
            M->SetStringField(TEXT("sender_type"),TEXT("player"));M->SetStringField(TEXT("text"),FString::Printf(TEXT("Fixture tell %02d"),I));
            Messages.Add(MakeShared<FJsonValueObject>(M));
        }
        Input->SetArrayField(TEXT("chat_events"),Messages);
        const auto Profile=MakeShared<FJsonObject>();
        int32 TickNumber=0,PeakControls=0;
        auto Step=[&](const TCHAR* Button,const TCHAR* Expected,const TCHAR* ExpectedMessage=nullptr)
        {
            if(*Button && !Host->ClickPluginRow(Plugin->Id,Button))
            {AddError(FString::Printf(TEXT("No active native button %s in the previous panel"),Button));return false;}
            if(*Button && (Plugin->PluginEvents.Num()!=1 || Plugin->PluginEvents[0]->AsObject()->GetStringField(TEXT("type"))!=TEXT("click")
                ||Plugin->PluginEvents[0]->AsObject()->GetStringField(TEXT("id"))!=Button))
            {AddError(FString::Printf(TEXT("Native button did not queue its click: %s"),Button));return false;}
            Input->SetArrayField(TEXT("events"),Plugin->PluginEvents);
            Plugin->PluginEvents.Reset();
            Input->SetNumberField(TEXT("time"),20.+2.*TickNumber++);
            TSharedPtr<FJsonObject> Out;
            if(!Bundle.Step(Input,Profile,Out,Error) || !Out)
            {AddError(FString::Printf(TEXT("Bundle step %s failed: %s"),Button,*Error));return false;}
            Input->SetArrayField(TEXT("chat_events"),{});
            const TSharedPtr<FJsonObject>* Saved=nullptr;
            if(Out->TryGetObjectField(TEXT("state"),Saved))Input->SetObjectField(TEXT("state"),*Saved);
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if(!Out->TryGetArrayField(TEXT("ui"),Rows)||Rows->Num()>128||!Host->ValidatePluginUI(*Rows,Error))
            {AddError(FString::Printf(TEXT("Host rejected UI for %s: %s"),Button,*Error));return false;}
            Plugin->PanelRows=*Rows;
            int32 Count=0;bool Found=false,MessageFound=!ExpectedMessage;
            TFunction<void(const TArray<TSharedPtr<FJsonValue>>&,bool)> Visit;
            Visit=[&](const TArray<TSharedPtr<FJsonValue>>& Children,bool InPage)
            {
                for(const auto& Value:Children)
                {
                    ++Count;
                    const auto Row=Value->AsObject();
                    const FString Id=Row->GetStringField(TEXT("id"));
                    Found|=InPage&&Id==Expected;
                    if(InPage && ExpectedMessage && Id==Expected)
                    {
                        FString Text;
                        MessageFound=Row->TryGetStringField(TEXT("text"),Text) && Text.Contains(ExpectedMessage);
                    }
                    const TArray<TSharedPtr<FJsonValue>>* Nested=nullptr;
                    if(Row->TryGetArrayField(TEXT("children"),Nested))Visit(*Nested,InPage||Id==TEXT("ub_page"));
                }
            };
            Visit(*Rows,false);PeakControls=FMath::Max(PeakControls,Count);
            if(!Found || !MessageFound)
            {AddError(FString::Printf(TEXT("Click %s did not render expected page content %s %s"),Button,Expected,ExpectedMessage?ExpectedMessage:TEXT("")));return false;}
            AddInfo(FString::Printf(TEXT("%s: %d controls; expected page content %s"),*Button?Button:TEXT("Initial panel"),Count,Expected));
            return true;
        };
        if(!Step(TEXT(""),TEXT("ub_tg_AutoVendor.Enabled")))return false;
        const TPair<const TCHAR*,const TCHAR*> UB[]={
            {TEXT("ub_t_Main"),TEXT("ub_tg_AutoVendor.Enabled")},{TEXT("ub_t_Settings"),TEXT("ub_tools_list")},{TEXT("ub_t_Quests"),TEXT("ub_qt_tab_bar")},
            {TEXT("ub_t_AutoTinker"),TEXT("ub_tink_calculators")},{TEXT("ub_t_Aliases"),TEXT("ub_alias_pattern")},{TEXT("ub_t_Events"),TEXT("ub_ge_kind")},
            {TEXT("ub_t_ChatLog"),TEXT("ub_log_filter")},{TEXT("ub_t_Import"),TEXT("ub_retail_import")},{TEXT("ub_t_Player"),TEXT("ub_player_kind_int")},
            {TEXT("ub_t_PackSorter"),TEXT("ub_ps_open")}};
        for(const auto& Tab:UB)
        {
            if(!Step(Tab.Key,Tab.Value))return false;
            if(FCString::Strcmp(Tab.Key,TEXT("ub_t_ChatLog"))==0)
            {
                if(!Step(TEXT("ub_log_history_next"),TEXT("ub_log_msg_11"),TEXT("Fixture tell 02"))
                    ||!Step(TEXT("ub_log_history_prev"),TEXT("ub_log_msg_1"),TEXT("Fixture tell 12")))return false;
            }
        }
        if(!Step(TEXT("ub_grp_ILT"),TEXT("ub_tg_Leaftide.AutoClapEnabled")))return false;
        const TPair<const TCHAR*,const TCHAR*> ILT[]={
            {TEXT("ub_i_Main"),TEXT("ub_tg_Leaftide.AutoClapEnabled")},{TEXT("ub_i_QB"),TEXT("ub_qb_filter")},{TEXT("ub_i_Bank"),TEXT("ub_bank_title")},
            {TEXT("ub_i_Trans"),TEXT("ub_tx_filters")},{TEXT("ub_i_XPCalc"),TEXT("ub_xp_level")},{TEXT("ub_i_Augs"),TEXT("ub_aug_head")},
            {TEXT("ub_i_Enl"),TEXT("ub_enl_inputs")},{TEXT("ub_i_Pets"),TEXT("ub_pet_bar")},{TEXT("ub_i_Tracking"),TEXT("ub_track_edit")},
            {TEXT("ub_i_Split"),TEXT("ub_ltimb_target")},{TEXT("ub_i_Jewelry"),TEXT("ub_ltimb_materials")}};
        for(const auto& Tab:ILT)if(!Step(Tab.Key,Tab.Value))return false;
        if(!Step(TEXT("ub_grp_UB"),UB[UE_ARRAY_COUNT(UB)-1].Value))return false;
        AddInfo(FString::Printf(TEXT("Verified all %d tabs and populated history paging; peak %d/256 controls"),
            int32(UE_ARRAY_COUNT(UB)+UE_ARRAY_COUNT(ILT)),PeakControls));
        return true;
    }

    const auto Init=UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
    auto* W=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Init);
    auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);auto* GI=NewObject<UGameInstance>(GEngine);W->SetGameInstance(GI);
    Context.OwningGameInstance=GI;Context.SetCurrentWorld(W);GI->OnWorldChanged(nullptr,W);GI->Init();
    auto* H=GI->GetSubsystem<UACEPluginSubsystem>();auto* C=GI->GetSubsystem<UACEClientSubsystem>();
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/PublicAPI")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    H->StorageRoot=Root;H->Settings=MakeShared<FJsonObject>();H->bCatalogOnlyTest=true;
    ON_SCOPE_EXIT {GI->Shutdown();GEngine->DestroyWorldContext(W);W->DestroyWorld(false);IFileManager::Get().DeleteDirectory(*Root,false,true);};
    const FString Installed=Root/TEXT("Installed/thirdparty");IFileManager::Get().MakeDirectory(*Installed,true);
    FFileHelper::SaveStringToFile(TEXT(R"({"api":2,"mode":"automation","policy":"ucm","id":"thirdparty","name":"API Workbench","presentation":{"title":"Quest Tracker","icon":"tracker.png"},"permissions":["cast","combat","navigation","inventory","loot","fellowship","confirm","say","chat","state","ui","markers","waypoint","messaging","commands","profiles"]})"),*(Installed/TEXT("plugin.json")));
    FFileHelper::SaveStringToFile(TEXT(R"({"combat":"off","buffing":false,"recovery":false,"looting":false,"navigation":false})"),*(Installed/TEXT("default.json")));
    FFileHelper::SaveStringToFile(TEXT("assert(type(builtinpolicy)=='function' and type(builtinprofile)=='table');return function(s,p) return {status='custom'} end"),*(Installed/TEXT("main.lua")));
    H->Discover();auto P=H->Find(TEXT("thirdparty"));if(!TestTrue(TEXT("API 2 discovered"),P&&P->Api==2&&P->IsPolicy()))return false;
    TestEqual(TEXT("Manifest title is visible before starting Lua"),P->DisplayTitle(),FString(TEXT("Quest Tracker")));
    TestEqual(TEXT("Manifest supplies custom toolbar artwork"),P->DisplayIcon(),FString(TEXT("tracker.png")));
    C->Session=MakeShared<FACESession>();auto& Session=*C->Session;Session.State=EACESessionState::InWorld;Session.PlayerGuid=0x50000001;Session.ServerName=TEXT("Public API Test");
    Session.PlayerPosition.CellId=0x7D64000D;Session.PlayerPosition.Location=FVector(34,104,12);Session.PlayerVitals.bValid=true;Session.PlayerVitals.Health=100;Session.PlayerVitals.MaxHealth=100;
    FACEWorldObject Player;Player.Guid=Session.PlayerGuid;Player.Name=TEXT("API character");Player.Position=Session.PlayerPosition;Player.bIsPlayer=true;Session.WorldObjects.Add(Player.Guid,Player);
    FACEWorldObject Rat;Rat.Guid=12;Rat.Name=TEXT("Red Rat");Rat.ItemType=ACEItemType::Creature;Rat.bHasPosition=true;Rat.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;Rat.Position=Session.PlayerPosition;Rat.Position.Location.X+=5;Session.WorldObjects.Add(Rat.Guid,Rat);
    TestEqual(TEXT("Third-party policy runs with zero official installations"),H->Plugins.Num(),1);
    H->SetEnabled(P->Id,true);
    {
        // A fork using its own ID and no .met file can opt in. Use a Lua local
        // to distinguish continuing the original VM from silently starting over.
        FString Why;
        TestNull(TEXT("Invalid death policy is rejected"),H->ParsePluginManifest(ParseAPI(TEXT(R"({"api":2,"id":"test","permissions":[],"stop_on_death":"false"})")),Why).Get());
        TestTrue(TEXT("Ordinary automation still stops by default"),P->StopsOnDeath());
        P->Manifest->SetBoolField(TEXT("stop_on_death"),false);
        P->Profile->SetBoolField(TEXT("stop_on_death"),true);
        if(!TestTrue(TEXT("Start default stop case"),H->Start(P->Id)))return false;
        Session.PlayerVitals.Health=0;H->Tick(0);
        TestTrue(TEXT("Player stop choice overrides manifest"),!P->Running&&!P->VM&&P->Status.Contains(TEXT("died")));
        Session.PlayerVitals.Health=100;H->Tick(0);
        TestFalse(TEXT("A stopped plugin stays stopped after a health update"),P->Running);
        P->Profile->RemoveField(TEXT("stop_on_death"));
        if(!TestTrue(TEXT("Start opt-in fork"),H->Start(P->Id)))return false;
        auto Original=P->VM=MakeShared<FACEPluginVM>();
        if(!TestTrue(TEXT("Load death probe"),Original->Load(TEXT(R"(
            local deaths=0
            return function(s,p)
              if s.health==0 then
                assert(s.dead and not s.ready)
                deaths=deaths+1
                return {status='dead',action='face',heading=47,state={observed=true},
                        profile_patch={unexpected=true},requests={{service='notice',text='unexpected'}}}
              end
              return {status=deaths==1 and 'recovered' or 'lost death'}
            end
        )"),Why)))return false;
        H->MovementOwner=P->Id;H->FaceHeading=90;H->PhysicalAttackOwner=P->Id;H->PhysicalAttackTarget=Rat.Guid;
        P->WaitAction=TEXT("loot");P->CombatTransitionIntent=ParseAPI(TEXT(R"({"action":"attack"})"));
        P->NextDecision=P->NextAction=FPlatformTime::Seconds()+30;
        H->DeferredBuffOwner=P->Id;H->DeferredBuffIntent=ParseAPI(TEXT(R"({"action":"cast"})"));
        Session.PlayerVitals.Health=0;Session.OnVitalsUpdated.Broadcast(Session.PlayerVitals);H->Tick(0);
        TestTrue(TEXT("Death reaches the same running VM despite live action waits"),P->Running&&P->VM==Original&&P->Status==TEXT("dead"));
        TestTrue(TEXT("Death releases stale combat, steering, loot and buff requests"),H->MovementOwner.IsEmpty()&&!H->FaceHeading.IsSet()
            &&H->PhysicalAttackOwner.IsEmpty()&&!P->CombatTransitionIntent&&P->WaitAction.IsEmpty()&&!H->DeferredBuffIntent);
        TestTrue(TEXT("Dead output is local only"),P->SavedState&&P->SavedState->HasField(TEXT("observed"))
            &&!P->Profile->HasField(TEXT("unexpected"))&&H->Notice!=TEXT("unexpected"));
        Session.PlayerVitals.Health=75;Session.OnVitalsUpdated.Broadcast(Session.PlayerVitals);H->Tick(0);
        TestTrue(TEXT("First living tick retains the callback state"),P->Running&&P->VM==Original&&P->Status==TEXT("recovered"));
        Session.PlayerVitals.Health=0;H->Tick(0);H->Stop(P->Id);
        Session.PlayerVitals.Health=100;H->Tick(0);
        TestFalse(TEXT("Manual stop while dead cancels recovery"),P->Running);
        for(int Scenario=0;Scenario<3;++Scenario)
        {
            if(!TestTrue(TEXT("Restart before terminal event"),H->Start(P->Id)))return false;
            if(Scenario==2)
            {
                P->VM=MakeShared<FACEPluginVM>();
                TestTrue(TEXT("Load failing script"),P->VM->Load(TEXT("return function() error('death failure') end"),Why));
            }
            Session.PlayerVitals.Health=0;H->Tick(0);
            if(Scenario==0){TGuardValue<EACESessionState> Logout(Session.State,EACESessionState::Disconnected);H->Tick(0);}
            if(Scenario==1){TGuardValue<int32> Changed(Session.PlayerGuid,Session.PlayerGuid+1);H->Tick(0);}
            Session.PlayerVitals.Health=100;H->Tick(0);
            TestTrue(TEXT("Logout, character change and script errors end the original run"),!P->Running&&!P->VM);
            if(Scenario==2)TestTrue(TEXT("Death callback reports script error"),P->Status.StartsWith(TEXT("Script error")));
        }
        P->Manifest->RemoveField(TEXT("stop_on_death"));
        H->RefreshAutomationData();
    }
    TestTrue(TEXT("Independent UCM policy library loads with built-in UCM disabled"),H->Start(P->Id));
    TestTrue(TEXT("Custom ID owns native policy data"),H->PolicyPlugin()==P);H->RefreshAutomationData();
#if PLATFORM_WINDOWS
    if(FParse::Param(FCommandLine::Get(),TEXT("TestDecalTransport")))
    {
        const FString Dll=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../TestOutput/Decal/ChatFixture.dll"));
        if(!TestTrue(TEXT("Decal SDK fixture is installed"),FPaths::FileExists(Dll)))return false;
        const FString Fixture=TEXT("chatfixture");
        H->ToggleDecalHost(Fixture,Dll);
        ON_SCOPE_EXIT{if(H->HasDecalHost(Fixture))H->ToggleDecalHost(Fixture,Dll);};
        const double Deadline=FPlatformTime::Seconds()+10.;
        while(H->HasDecalHost(Fixture)&&H->Notice==TEXT("Starting Decal plugin.")&&FPlatformTime::Seconds()<Deadline)
        {
            H->TickDecalHost(0);
            FPlatformProcess::Sleep(.01f);
        }
        if(!TestEqual(TEXT("Decal SDK plugin completes startup alongside Lua"),H->Notice,FString(TEXT("Managed Decal plugin running."))))return false;
        auto CheckLuaTick=[&](const TCHAR* Label)
        {
            P->Status.Reset();
            P->NextDecision=0;
            H->Tick(0);
            return TestTrue(Label,P->Enabled&&P->Running&&P->Status==TEXT("custom"));
        };
        CheckLuaTick(TEXT("Starting a DLL keeps the installed Lua plugin executing"));
        H->Stop(P->Id);
        TestTrue(TEXT("Lua can load main.lua while Decal is active"),H->Start(P->Id)&&H->HasDecalHost(Fixture));
        CheckLuaTick(TEXT("Restarted Lua plugin produces output alongside Decal"));
        H->ToggleDecalHost(Fixture,Dll);
        TestFalse(TEXT("Decal fixture stopped"),H->HasDecalHost(Fixture));
        CheckLuaTick(TEXT("Stopping Decal keeps the Lua plugin executing"));
    }
#endif
    C->OnChatMessage.Broadcast(TEXT("Quest message"),TEXT(""),ACEChatMessageType::System);
    auto Snapshot=H->PublicSnapshot(*P);
    {
        TGuardValue<int64> RestoreXP(Session.PlayerVitals.AvailableExperience, 5000000001LL);
        TGuardValue<int32> RestoreRanks(Session.PlayerVitals.StrengthRanks, 12);
        TGuardValue<int32> RestoreHealth(Session.PlayerVitals.HealthRanks, 7);
        TGuardValue<int32> RestoreStrengthSpent(Session.PlayerVitals.StrengthXpSpent, 2500);
        TGuardValue<int32> RestoreHealthSpent(Session.PlayerVitals.HealthXpSpent, 750);
        TGuardValue<decltype(Session.PlayerVitals.Skills)> RestoreSkills(Session.PlayerVitals.Skills, {});
        auto& Skill = Session.PlayerVitals.Skills.AddDefaulted_GetRef();
        Skill.SkillId = 34;
        Skill.AdvancementClass = 3;
        Skill.Ranks = 2;
        Skill.XpSpent = 59;
        FACEClientPlugin Reader;
        Reader.Api = 2;
        Reader.Companion = true;
        Reader.SelectiveSnapshot = true;
        Reader.Profile = MakeShared<FJsonObject>();
        Reader.Permissions = {TEXT("data")};
        Reader.SnapshotFields = {TEXT("xp_training")};
        const auto Data = H->PublicSnapshot(Reader)->GetObjectField(TEXT("xp_training"));
        TestEqual(TEXT("XP planning retains balances above uint32"), Data->GetNumberField(TEXT("available")), 5000000001.);
        TestEqual(TEXT("XP planning reads attribute purchases"), Data->GetObjectField(TEXT("attributes"))->GetNumberField(TEXT("1")), 12.);
        TestEqual(TEXT("XP planning reads vital purchases"), Data->GetObjectField(TEXT("vitals"))->GetNumberField(TEXT("Health")), 7.);
        TestEqual(TEXT("Partial attribute XP remains observable"), Data->GetObjectField(TEXT("attribute_spent"))->GetNumberField(TEXT("1")), 2500.);
        TestEqual(TEXT("Partial vital XP remains observable"), Data->GetObjectField(TEXT("vital_spent"))->GetNumberField(TEXT("Health")), 750.);
        const auto SkillData = Data->GetObjectField(TEXT("skills"))->GetObjectField(TEXT("34"));
        TestEqual(TEXT("Skill balance includes partial rank XP"), SkillData->GetNumberField(TEXT("spent")), 59.);
        TestEqual(TEXT("Partial purchase retains skill ranks"), SkillData->GetNumberField(TEXT("ranks")), 2.);
        TestEqual(TEXT("Partial purchase retains training class"), SkillData->GetNumberField(TEXT("training")), 3.);
        Reader.Enabled = Reader.Running = true;
        Reader.Player = Session.PlayerGuid;
        Reader.Server = Session.ServerName;
        auto Spend = [&](const TCHAR* Target, double Id, double Amount, double ExpectedSpent)
        {
            auto Request = MakeShared<FJsonObject>();
            Request->SetStringField(TEXT("action"), TEXT("spend_xp"));
            Request->SetStringField(TEXT("target"), Target);
            Request->SetNumberField(TEXT("id"), Id);
            Request->SetNumberField(TEXT("amount"), Amount);
            Request->SetNumberField(TEXT("expected_spent"), ExpectedSpent);
            FString SpendError;
            return H->CompanionAction(Reader, Request, SpendError);
        };
        TestFalse(TEXT("XP data permission grants no spending access"), Spend(TEXT("attribute"), 1, 10, 2500));
        Reader.Permissions.Add(TEXT("spend_xp"));
        TestFalse(TEXT("XP request checks the prior investment"), Spend(TEXT("attribute"), 1, 10, 2499));
        TestFalse(TEXT("XP request rejects fractional amounts"), Spend(TEXT("attribute"), 1, 10.5, 2500));
        TestFalse(TEXT("XP request rejects an invalid vital"), Spend(TEXT("vital"), 2, 10, 750));
        TestTrue(TEXT("Attribute request accepts the observed investment"), Spend(TEXT("attribute"), 1, 10, 2500));
        TestTrue(TEXT("Vital request accepts the observed investment"), Spend(TEXT("vital"), 1, 10, 750));
        TestTrue(TEXT("Specialized skill request accepts the observed investment"), Spend(TEXT("skill"), 34, 10, 59));
        Skill.AdvancementClass = 1;
        TestFalse(TEXT("Untrained skill rejects XP"), Spend(TEXT("skill"), 34, 10, 59));
        Session.PlayerVitals.AvailableExperience = 9;
        TestFalse(TEXT("XP request rejects an amount above the balance"), Spend(TEXT("attribute"), 1, 10, 2500));
    }
    {
        // Upstream runs this fixture with no official plugins installed; stand in a
        // bare UCM entry for the UB settings reads and remove it afterwards.
        TSharedPtr<FACEClientPlugin> UCM=H->Find(TEXT("ucm"));const bool bTempUCM=!UCM.IsValid();
        if(bTempUCM){UCM=MakeShared<FACEClientPlugin>();UCM->Id=TEXT("ucm");UCM->Profile=MakeShared<FJsonObject>();H->Plugins.Add(UCM);}
        ON_SCOPE_EXIT{if(bTempUCM)H->Plugins.Remove(UCM);};
        if (!TestTrue(TEXT("Built-in UCM is available for settings reads"), UCM.IsValid())) return false;
        TGuardValue<TSharedPtr<FJsonObject>> RestoreProfile(UCM->Profile, MakeShared<FJsonObject>());
        UCM->Profile->SetNumberField(TEXT("radius"), 60);
        UCM->Profile->SetNumberField(TEXT("health_threshold"), 0);
        UCM->Profile->SetBoolField(TEXT("autostack"), true);
        UCM->Profile->SetStringField(TEXT("protection_custom"), TEXT("AF"));
        FACEClientPlugin Reader;
        Reader.Api = 2;
        Reader.Companion = true;
        Reader.SelectiveSnapshot = true;
        Reader.Profile = MakeShared<FJsonObject>();
        Reader.SnapshotFields = {TEXT("ucm_vt_settings")};
        Reader.Permissions = {TEXT("data")};
        const auto Settings = H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"));
        TestEqual(TEXT("VT attack range uses retail distance units"), Settings->GetNumberField(TEXT("attackdistance")), 0.25);
        TestEqual(TEXT("VT recharge threshold retains explicit zero"), Settings->GetNumberField(TEXT("recharge-norm-hitp")), 0.);
        TestTrue(TEXT("VT auto-stack reads the profile override"), Settings->GetBoolField(TEXT("autostack")));
        TestEqual(TEXT("VT custom protection retains its selection"), Settings->GetStringField(TEXT("buffprofile-prots")), FString(TEXT("AF")));
        TestEqual(TEXT("VT unset approach range uses UCM default"), Settings->GetNumberField(TEXT("approachdistance")), 0.25);
        UCM->Profile->SetNumberField(TEXT("skill_margin"), 19);
        const auto Inherited = H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"));
        TestEqual(TEXT("Missing buff override inherits hunt margin"), Inherited->GetNumberField(TEXT("spelldiffexcessthreshold-buff")), 19.);
        for (const auto& Pair : Settings->Values)
        {
            // Start fresh for each name: retail aliases can share a UCM key.
            UCM->Profile = MakeShared<FJsonObject>();
            const auto Before = H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"))->TryGetField(Pair.Key);
            TArray<FString> Candidates;
            if (Before->Type == EJson::Boolean) Candidates.Add(Before->AsBool() ? TEXT("false") : TEXT("true"));
            else if (Before->Type == EJson::String) Candidates.Add(TEXT("AF"));
            else Candidates = {TEXT("3"), TEXT("2"), TEXT("0.25"), TEXT("0.125"), TEXT("1"), TEXT("0")};
            bool Verified = false;
            for (const FString& Value : Candidates)
            {
                if (Before->Type == EJson::Number && Before->AsNumber() == FCString::Atod(*Value)) continue;
                TArray<FString> Issues;
                const auto Command = ACEVTProfile::CompileCommand(FString(TEXT("/ucm opt set ")) + FString(Pair.Key) + TEXT(" ") + Value, Issues);
                if (!Command || !Issues.IsEmpty() || !Command->HasField(TEXT("key")) || !Command->HasField(TEXT("value"))) continue;
                UCM->Profile->SetField(Command->GetStringField(TEXT("key")), Command->TryGetField(TEXT("value")));
                const auto After = H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"))->TryGetField(Pair.Key);
                Verified = After->Type == Before->Type &&
                    (After->Type == EJson::Boolean ? After->AsBool() == (Value == TEXT("true")) :
                     After->Type == EJson::String ? After->AsString() == Value :
                     FMath::IsNearlyEqual(After->AsNumber(), FCString::Atod(*Value)));
                break;
            }
            TestTrue(FString(TEXT("VT option write/read round trip: ")) + Pair.Key, Verified);
        }
        for (const FString School : {TEXT("life"), TEXT("item"), TEXT("creature")})
        {
            const FString Name = TEXT("buffwithuntrained-") + School;
            UCM->Profile = MakeShared<FJsonObject>();
            TestFalse(Name + TEXT(" has no implicit character level cap"), H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"))->HasField(Name));
            TArray<FString> Issues;
            const auto Command = ACEVTProfile::CompileCommand(TEXT("/ucm opt set ") + Name + TEXT(" 0"), Issues);
            if (!TestTrue(Name + TEXT(" accepts zero"), Command.IsValid() && Issues.IsEmpty() && Command->HasField(TEXT("key")))) continue;
            UCM->Profile->SetField(Command->GetStringField(TEXT("key")), Command->TryGetField(TEXT("value")));
            const auto Values = H->PublicSnapshot(Reader)->GetObjectField(TEXT("ucm_vt_settings"));
            double Level = -1;
            TestTrue(Name + TEXT(" returns explicit zero"), Values->TryGetNumberField(Name, Level) && Level == 0);
        }
        Reader.Permissions.Reset();
        TestFalse(TEXT("Reading VT settings requires data permission"), H->PublicSnapshot(Reader)->HasField(TEXT("ucm_vt_settings")));
    }
    {
        TGuardValue<FACEFellowshipInfo> RestoreFellowship(Session.Fellowship, FACEFellowshipInfo{});
        Session.Fellowship.bValid = true;
        Session.Fellowship.bShareXP = false;
        Session.Fellowship.bEvenShare = true;
        FACEFellowshipMember Member;
        Member.Guid = Session.PlayerGuid;
        Member.Level = 275;
        Session.Fellowship.Members.Add(Member);
        FACEClientPlugin Observer;
        Observer.Api = 2;
        Observer.Companion = true;
        Observer.SelectiveSnapshot = true;
        Observer.Permissions = {TEXT("data")};
        Observer.Profile = MakeShared<FJsonObject>();
        Observer.SnapshotFields = {TEXT("fellowship")};
        const auto Party = H->PublicSnapshot(Observer)->GetObjectField(TEXT("fellowship"));
        TestFalse(TEXT("Companion reads disabled fellowship XP sharing"), Party->GetBoolField(TEXT("share_xp")));
        TestTrue(TEXT("Companion reads even XP splitting independently"), Party->GetBoolField(TEXT("even_split")));
        Observer.Enabled = Observer.Running = true;
        Observer.Player = Session.PlayerGuid;
        Observer.Server = Session.ServerName;
        {
            TGuardValue<uint32> RestoreOptions(Session.CharacterOptions1, 0x00000004u);
            const auto OptionRequest = ParseAPI(TEXT(R"({"action":"player_option","option":0,"enabled":true})"));
            FString OptionError;
            TestFalse(TEXT("Roster observer cannot change player options"), H->CompanionAction(Observer, OptionRequest, OptionError));
            TestEqual(TEXT("Denied option preserves all flags"), Session.GetCharacterOptions1(), 0x00000004u);
            Observer.Permissions.Add(TEXT("player_options"));
            TestTrue(TEXT("Granted option request reaches the session"), H->CompanionAction(Observer, OptionRequest, OptionError));
            TestEqual(TEXT("Enabling auto-repeat preserves unrelated flags"), Session.GetCharacterOptions1(), 0x00000006u);
            OptionRequest->SetBoolField(TEXT("enabled"), false);
            TestTrue(TEXT("Granted option can be disabled"), H->CompanionAction(Observer, OptionRequest, OptionError));
            TestEqual(TEXT("Disabling auto-repeat clears only its bit"), Session.GetCharacterOptions1(), 0x00000004u);
            OptionRequest->SetNumberField(TEXT("option"), 53);
            TestFalse(TEXT("Reserved option cannot be sent"), H->CompanionAction(Observer, OptionRequest, OptionError));
            OptionRequest->SetNumberField(TEXT("option"), 0.5);
            TestFalse(TEXT("Fractional option cannot be sent"), H->CompanionAction(Observer, OptionRequest, OptionError));
            OptionRequest->SetNumberField(TEXT("option"), 0);
            OptionRequest->SetStringField(TEXT("enabled"), TEXT("true"));
            TestFalse(TEXT("Text cannot substitute for a boolean option"), H->CompanionAction(Observer, OptionRequest, OptionError));
            OptionRequest->RemoveField(TEXT("enabled"));
            TestFalse(TEXT("Missing option value cannot clear a flag"), H->CompanionAction(Observer, OptionRequest, OptionError));
        }
        const auto Open = ParseAPI(TEXT(R"({"action":"fellowship","operation":"open"})"));
        FString FellowshipError;
        TestFalse(TEXT("Reading the roster does not grant fellowship management"), H->CompanionAction(Observer, Open, FellowshipError));
        TestTrue(TEXT("Missing fellowship grant is identified"), FellowshipError.Contains(TEXT("not permitted")));
        Observer.Permissions.Add(TEXT("fellowship"));
        Session.Fellowship.LeaderGuid = 123;
        TestFalse(TEXT("Fellowship grant alone cannot change openness"), H->CompanionAction(Observer, Open, FellowshipError));
        TestEqual(TEXT("Nonleader receives a leadership error"), FellowshipError, FString(TEXT("Fellowship leader permission is required")));
        Session.Fellowship.LeaderGuid = Session.PlayerGuid;
        Session.Fellowship.bLocked = true;
        Session.Fellowship.bOpen = false;
        TestFalse(TEXT("Companion cannot open a locked fellowship"), H->CompanionAction(Observer, Open, FellowshipError));
        TestEqual(TEXT("Locked fellowship is reported"), FellowshipError, FString(TEXT("Fellowship is locked")));
        Session.Fellowship.bLocked = false;
        TestTrue(TEXT("Leader can request an open fellowship"), H->CompanionAction(Observer, Open, FellowshipError));
        TestFalse(TEXT("Accepted companion request waits for server state"), Session.Fellowship.bOpen);
        const auto& Members = Party->GetArrayField(TEXT("members"));
        if (TestEqual(TEXT("Companion receives fellowship roster"), Members.Num(), 1))
            TestEqual(TEXT("Companion reads fellowship member level"), Members[0]->AsObject()->GetNumberField(TEXT("level")), 275.);
    }
    {
        Session.WorldObjects[Player.Guid].ContainersCapacity=7;
        FACEWorldObject Pack;Pack.Guid=810001;Pack.ContainerId=Player.Guid;Pack.ItemsCapacity=24;Pack.ContainersCapacity=2;
        FACEWorldObject Focus;Focus.Guid=810002;Focus.ContainerId=Player.Guid;Focus.ObjectDescriptionFlags=ACEObjectDescFlag::RequiresPackSlot;
        FACEWorldObject Inner;Inner.Guid=810003;Inner.ContainerId=Pack.Guid;Inner.ItemsCapacity=10;
        Session.WorldObjects.Add(Pack.Guid,Pack);Session.WorldObjects.Add(Focus.Guid,Focus);Session.WorldObjects.Add(Inner.Guid,Inner);
        const auto WithPacks=H->PublicSnapshot(*P);
        TestEqual(TEXT("A top-level pack and focus each occupy a side slot"),WithPacks->GetNumberField(TEXT("free_container_slots")),5.);
        bool FoundPack=false;
        for(const auto& Entry:WithPacks->GetArrayField(TEXT("packs")))
        {
            const auto Bag=Entry->AsObject();
            if(Bag->GetNumberField(TEXT("id"))!=Pack.Guid)continue;
            FoundPack=true;
            TestEqual(TEXT("A nested pack consumes a slot in its parent"),Bag->GetNumberField(TEXT("free_container_slots")),1.);
        }
        TestTrue(TEXT("Carried pack publishes its side-slot count"),FoundPack);
        Session.WorldObjects.Remove(Inner.Guid);Session.WorldObjects.Remove(Focus.Guid);Session.WorldObjects.Remove(Pack.Guid);
        Session.WorldObjects[Player.Guid].ContainersCapacity=Player.ContainersCapacity;
    }
    {
        TGuardValue<TArray<FACEActiveEnchantment>> RestoreEffects(Session.ActiveEnchantments,{});
        FACEBinaryWriter Cooldown;
        Cooldown.WriteUInt16(0x8000+213);Cooldown.WriteUInt16(1);Cooldown.WriteUInt16(0);Cooldown.WriteUInt16(0);
        Cooldown.WriteUInt32(0);Cooldown.WriteDouble(-60.);Cooldown.WriteDouble(120.);Cooldown.WriteUInt32(Session.PlayerGuid);
        Cooldown.WriteFloat(0);Cooldown.WriteFloat(0);Cooldown.WriteDouble(0);
        Cooldown.WriteUInt32(0x01000000);Cooldown.WriteUInt32(0);Cooldown.WriteFloat(0);
        FACEBinaryReader R(Cooldown.GetData());Session.HandleMagicUpdateEnchantment(R);
        TestEqual(TEXT("Default UI enchantment view still excludes cooldowns"),C->GetActiveEnchantments().Num(),0);
        TestEqual(TEXT("Automation view can read the server cooldown registry"),C->GetActiveEnchantments(true).Num(),1);
        const auto Native=H->Snapshot();
        const auto Public=H->PublicSnapshot(*P);
        FACEClientPlugin Observer;Observer.Api=2;Observer.Companion=true;Observer.SelectiveSnapshot=true;
        Observer.Profile=MakeShared<FJsonObject>(); // Discovery supplies this for installed companions.
        Observer.Permissions={TEXT("data")};Observer.SnapshotFields={TEXT("cooldowns")};
        const auto Selective=H->PublicSnapshot(Observer);
        {
            if(!TestTrue(TEXT("Load retail spell metadata for enchantment polarity"),GI->GetSubsystem<UACEDatSubsystem>()->LoadDatDirectory(ACETestDatDirectory())))return false;
            TGuardValue<TArray<FACEActiveEnchantment>> RestoreRegistry(Session.ActiveEnchantments,Session.ActiveEnchantments);
            for(int32 SpellId:{2,3,32760})
            {
                FACEActiveEnchantment Effect{};Effect.SpellId=SpellId;Effect.Duration=-1;
                Session.ActiveEnchantments.Add(Effect);
            }
            Observer.SnapshotFields={TEXT("character_enchantments")};
            const auto Effects=H->PublicSnapshot(Observer)->GetArrayField(TEXT("character_enchantments"));
            if(!TestEqual(TEXT("UtilityBelt receives the cooldown and all three spell rows"),Effects.Num(),4))return false;
            for(const auto& Entry:Effects)
            {
                const auto Row=Entry->AsObject();
                const int32 Id=int32(Row->GetNumberField(TEXT("id")));
                if(Id==2 || Id==3)
                {
                    bool Beneficial=false;
                    TestTrue(TEXT("Strength Self and Weakness Other have known DAT polarity"),
                        Row->TryGetBoolField(TEXT("beneficial"),Beneficial) && Beneficial==(Id==2));
                    TestEqual(TEXT("Both spells use creature enchantment"),Row->GetNumberField(TEXT("school")),4.);
                }
                else TestFalse(TEXT("Cooldown and unknown spell have no inferred polarity"),Row->HasField(TEXT("beneficial")));
            }
            Observer.SnapshotFields={TEXT("cooldowns")};
        }
        FString BundlePath;
        if (FParse::Value(FCommandLine::Get(), TEXT("UtilityBeltScript="), BundlePath))
        {
            FString ManifestText;
            TSharedPtr<FJsonObject> Manifest;
            const FString Path = FPaths::GetPath(BundlePath) / TEXT("plugin.json");
            if (!TestTrue(TEXT("Load packaged UtilityBelt manifest"), FFileHelper::LoadFileToString(ManifestText,*Path)
                && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ManifestText),Manifest))) return false;
            Observer.SnapshotFields.Reset();
            for (const auto& Field : Manifest->GetArrayField(TEXT("snapshot_fields"))) Observer.SnapshotFields.Add(Field->AsString());
            FACEPosition Sanctuary;
            Sanctuary.CellId = int32(0xFF000001u);
            Sanctuary.Location = FVector(2,3,4);
            Session.PlayerPositionQualities.Add(4,Sanctuary);
            Session.PlayerDataIds.Add(8,0xFEDCBA98u);
            Session.PlayerInstanceIds.Add(11,0x89ABCDEFu);
            Session.WorldObjects[Rat.Guid].bHasServerPhysicsDescription=true;
            Session.WorldObjects[Player.Guid].bPhysicsDescriptionPending=true;
            Session.WorldObjects[Player.Guid].bHasServerPhysicsDescription=true;
            const auto Packaged = H->PublicSnapshot(Observer);
            const TSharedPtr<FJsonObject>* PhysicsIds=nullptr;
            TestTrue(TEXT("UtilityBelt distinguishes live physics from retained world records"),
                Packaged->TryGetObjectField(TEXT("physics_object_ids"),PhysicsIds) &&
                (*PhysicsIds)->HasField(FString::FromInt(Rat.Guid)) &&
                !(*PhysicsIds)->HasField(FString::FromInt(Player.Guid)));
            Session.WorldObjects[Player.Guid]=Player;
            Session.WorldObjects[Rat.Guid]=Rat;
            const TSharedPtr<FJsonObject>* DataIds = nullptr;
            const TSharedPtr<FJsonObject>* InstanceIds = nullptr;
            TestTrue(TEXT("Installed UtilityBelt receives unsigned character IDs"),
                Packaged->TryGetObjectField(TEXT("char_dids"),DataIds) &&
                Packaged->TryGetObjectField(TEXT("char_iids"),InstanceIds) &&
                (*DataIds)->GetNumberField(TEXT("8")) == double(0xFEDCBA98u) &&
                (*InstanceIds)->GetNumberField(TEXT("11")) == double(0x89ABCDEFu));
            Session.PlayerDataIds.Remove(8);
            Session.PlayerInstanceIds.Remove(11);
            const TSharedPtr<FJsonObject>* Positions = nullptr;
            const TSharedPtr<FJsonObject>* Saved = nullptr;
            TestTrue(TEXT("Installed UtilityBelt receives unsigned sanctuary landcell and coordinates"),
                Packaged->TryGetObjectField(TEXT("char_positions"),Positions) &&
                (*Positions)->TryGetObjectField(TEXT("4"),Saved) &&
                (*Saved)->GetNumberField(TEXT("cell")) == double(0xFF000001u) &&
                (*Saved)->GetNumberField(TEXT("y")) == 3.);
            Session.PlayerPositionQualities.Remove(4);
            double Sequence = -1;
            TestTrue(TEXT("Packaged companion receives the session teleport sequence"),
                Packaged->TryGetNumberField(TEXT("teleport_sequence"),Sequence) && Sequence == C->GetTeleportSeq());
        }
        for(const auto& State:{Native,Public,Selective})
        {
            double Seconds=0.;
            TestTrue(TEXT("Native UCM, API 2 and selective companions receive decimal cooldown IDs and remaining seconds"),
                State->GetObjectField(TEXT("cooldowns"))->TryGetNumberField(TEXT("213"),Seconds) && Seconds>55. && Seconds<=60.);
            TestFalse(TEXT("Cooldown map uses property 280 ID without the enchantment high bit"),State->GetObjectField(TEXT("cooldowns"))->HasField(TEXT("32981")));
        }
        TestTrue(TEXT("Cooldowns do not leak into beneficial or harmful spell lists"),Native->GetArrayField(TEXT("enchantments")).IsEmpty()
            && Native->GetArrayField(TEXT("harmful_enchantments")).IsEmpty());
        if(!Session.ActiveEnchantments.IsEmpty())Session.ActiveEnchantments[0].ReceivedAt-=121.;
        TestEqual(TEXT("Expired cooldown is zero without waiting for a removal event"),H->Snapshot()->GetObjectField(TEXT("cooldowns"))->GetNumberField(TEXT("213")),0.);
        FACEBinaryWriter Remove;Remove.WriteUInt16(0x8000+213);Remove.WriteUInt16(1);
        FACEBinaryReader RR(Remove.GetData());Session.HandleMagicRemoveEnchantment(RR);
        TestFalse(TEXT("Server removal clears the cooldown key"),H->Snapshot()->GetObjectField(TEXT("cooldowns"))->HasField(TEXT("213")));
    }
    {
        FACEClientPlugin Observer;Observer.Api=2;Observer.Companion=true;Observer.SelectiveSnapshot=true;
        Observer.Permissions={TEXT("data")};Observer.SnapshotFields={TEXT("char_ints"),TEXT("health"),TEXT("character_name"),TEXT("action_serial"),TEXT("action_events"),TEXT("inventory_failure_serial"),TEXT("inventory_failure_item"),TEXT("inventory_failure_error")};
        UACEPluginSubsystem::FCompanionReadBatch Batch;
        TGuardValue<UACEPluginSubsystem::FCompanionReadBatch*> Guard(H->CompanionReadBatch,&Batch);
        const auto Small=H->PublicSnapshot(Observer);
        TestTrue(TEXT("Selective data exposes character qualities and action counter"),Small->HasField(TEXT("char_ints"))&&Small->HasField(TEXT("action_serial")));
        TestEqual(TEXT("Selective data keeps requested health"),Small->GetNumberField(TEXT("health")),100.);
        TestFalse(TEXT("Character observer never builds full gameplay data"),Batch.Data.IsValid());
        TestTrue(TEXT("Correlated completion history is available to lightweight readers"),Small->HasTypedField<EJson::Array>(TEXT("action_events")));
        TestTrue(TEXT("Inventory failure correlation is lightweight"),Small->HasField(TEXT("inventory_failure_serial"))&&Small->HasField(TEXT("inventory_failure_item"))&&Small->HasField(TEXT("inventory_failure_error")));
        const uint32 BeforeRefusal=Session.GetInventoryFailureSerial();
        FACEBinaryWriter RejectedGive;RejectedGive.WriteUInt32(0xC00007A1u);RejectedGive.WriteUInt32(17);
        FACEBinaryReader RefusalReader(RejectedGive.GetData());Session.HandleInventoryServerSaveFailed(RefusalReader);
        const auto Refusal=H->PublicSnapshot(Observer);
        TestEqual(TEXT("Server rejection advances companion receipt serial"),Refusal->GetNumberField(TEXT("inventory_failure_serial")),double(BeforeRefusal+1));
        TestEqual(TEXT("Companion receives the unsigned rejected item ID"),Refusal->GetNumberField(TEXT("inventory_failure_item")),double(0xC00007A1u));
        TestEqual(TEXT("Companion receives the server rejection code"),Refusal->GetNumberField(TEXT("inventory_failure_error")),17.);
        TestFalse(TEXT("Unused inventory never crosses into Lua"),Small->HasField(TEXT("inventory")));
        TestFalse(TEXT("Unused nearby objects never cross into Lua"),Small->HasField(TEXT("objects")));
        TestTrue(TEXT("Events and capability envelope survive field selection"),Small->HasField(TEXT("events"))&&Small->HasField(TEXT("capabilities")));
        Observer.SnapshotFields={TEXT("inventory"),TEXT("inventory_revision"),TEXT("appraisal_revision")};
        const auto InventoryOnly=H->PublicSnapshot(Observer);
        TestTrue(TEXT("Inventory observer receives cached item data"),InventoryOnly->HasField(TEXT("inventory"))&&InventoryOnly->HasField(TEXT("inventory_revision")));
        TestFalse(TEXT("Inventory observer skips spells, targets and full snapshot construction"),Batch.Data.IsValid()||InventoryOnly->HasField(TEXT("spells"))||InventoryOnly->HasField(TEXT("targets")));
        Observer.SnapshotFields={TEXT("hunt_ledger"),TEXT("supply_ledger")};
        H->UpdateLedgers();H->HuntLedger.XP=90;
        FACESupplyEntry Supply;Supply.Name=TEXT("Arrows");Supply.Count=33;H->LedgerSupplies.Add(Supply);
        const auto Ledgers=H->PublicSnapshot(Observer);
        const auto* Tracked=Ledgers->TryGetField(TEXT("supply_ledger")).Get();
        TestTrue(TEXT("Companion reads native hunt and supply counts without ledger installations"),
            Ledgers->GetObjectField(TEXT("hunt_ledger"))->GetNumberField(TEXT("xp"))==90&&Tracked&&
            !Tracked->AsArray().IsEmpty()&&Tracked->AsArray().Last()->AsObject()->GetNumberField(TEXT("count"))==33);
        TestFalse(TEXT("Ledger-only observers skip full gameplay snapshot"),Batch.Data.IsValid());
        Observer.SnapshotFields={TEXT("char_ints"),TEXT("action_serial"),TEXT("action_events"),TEXT("hunt_ledger"),TEXT("supply_ledger")};
        Observer.Permissions.Reset();const auto Restricted=H->PublicSnapshot(Observer);
        TestFalse(TEXT("Field requests cannot grant data permission"),Restricted->HasField(TEXT("char_ints"))||Restricted->HasField(TEXT("action_serial"))||Restricted->HasField(TEXT("action_events"))||Restricted->HasField(TEXT("supply_ledger"))||Restricted->HasField(TEXT("hunt_ledger")));
    }
    {
        FACEClientPlugin Observer;Observer.Api=2;Observer.Companion=true;Observer.SelectiveSnapshot=true;
        Observer.Permissions={TEXT("data")};
        Observer.SnapshotFields={TEXT("inventory"),TEXT("inventory_truncated")};
        const int32 Existing=H->PublicSnapshot(Observer)->GetArrayField(TEXT("inventory")).Num();
        TArray<int32> Added;
        for(int32 Index=Existing;Index<1025;++Index)
        {
            FACEWorldObject Item;Item.Guid=910000+Index;Item.Name=TEXT("Inventory boundary fixture");Item.ContainerId=Session.PlayerGuid;
            if(!TestFalse(TEXT("Fixture ID is unused"),Session.WorldObjects.Contains(Item.Guid)))return false;
            Session.WorldObjects.Add(Item.Guid,Item);Added.Add(Item.Guid);
            if(Index>=1023)
            {
                ++Session.InventoryDataRevision;
                const auto Result=H->PublicSnapshot(Observer);
                TestEqual(TEXT("Public inventory is capped at 1024 rows"),Result->GetArrayField(TEXT("inventory")).Num(),1024);
                TestTrue(TEXT("Host reports truncation only when an owned row was omitted"),
                    Result->HasTypedField<EJson::Boolean>(TEXT("inventory_truncated")) &&
                    Result->GetBoolField(TEXT("inventory_truncated"))==(Index==1024));
            }
        }
        for(int32 Id:Added)Session.WorldObjects.Remove(Id);
        ++Session.InventoryDataRevision;
        TestFalse(TEXT("Truncation resets after inventory shrinks"),H->PublicSnapshot(Observer)->GetBoolField(TEXT("inventory_truncated")));
    }
    for(const TCHAR* Field:{TEXT("inventory"),TEXT("spells"),TEXT("skills"),TEXT("targets"),TEXT("corpses"),TEXT("vendor_stock"),TEXT("fellowship"),TEXT("it_objects"),TEXT("packs"),TEXT("chat_events"),TEXT("events"),TEXT("capabilities")})TestTrue(FString(TEXT("Public snapshot includes "))+Field,Snapshot->HasField(Field));
    TestEqual(TEXT("Chat independent of UCM"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),1);
    for(int32 I=0;I<300;++I)C->OnChatMessage.Broadcast(FString::FromInt(I),TEXT(""),ACEChatMessageType::System);
    int32 QuestLine=0;
    for(int32 Count:{128,128,44})
    {
        const auto Batch=H->PublicSnapshot(*P);const auto& Events=Batch->GetArrayField(TEXT("chat_events"));
        TestEqual(TEXT("API 2 receives bounded chat pages"),Events.Num(),Count);
        TestFalse(TEXT("API 2 burst retains every event"),Batch->GetBoolField(TEXT("chat_gap")));
        for(const auto& Event:Events)TestEqual(TEXT("Full automation snapshot preserves paged chat order"),Event->AsObject()->GetStringField(TEXT("raw_text")),FString::FromInt(QuestLine++));
        TestEqual(TEXT("Public snapshot exposes remaining chat"),Batch->GetNumberField(TEXT("chat_pending")),double(300-QuestLine));
    }
    FString Error;TSharedPtr<FJsonObject> Output;
    {
        FACEWorldObject Pet=Rat;Pet.Guid=999;Pet.PetOwnerId=Session.PlayerGuid;
        Session.WorldObjects.Add(Pet.Guid,Pet);
        TestTrue(TEXT("Live owned pet suppresses another summon"),H->PublicSnapshot(*P)->GetBoolField(TEXT("owned_pet")));
        Session.WorldObjects[Pet.Guid].PhysicsState|=ACEPhysicsState::NoDraw;
        TestFalse(TEXT("Despawned pet awaiting delete no longer blocks summoning"),H->PublicSnapshot(*P)->GetBoolField(TEXT("owned_pet")));
        Session.WorldObjects.Remove(Pet.Guid);
    }
    {
        FACEPluginVM FilterScript;
        TestTrue(TEXT("Chat-filter Lua loads"),FilterScript.Load(TEXT("return function() return {chat_filters={{id='quests',contains=' solves (',sender='',chat_type=6,window=0,seconds=10}}} end"),Error));
        TestTrue(TEXT("Lua decodes declarative chat filters"),FilterScript.Step(Snapshot,P->Profile,Output,Error));
        TestFalse(TEXT("Read-only chat permission alone cannot hide messages"),H->ApplyPublicOutput(*P,Output,Error));
        P->Permissions.Add(TEXT("chat_filter"));
        TestTrue(TEXT("Opt-in display filters are accepted"),H->ApplyPublicOutput(*P,Output,Error));
        const FString Dump=TEXT("samplequest - 1 solves (12345)\"Quest\" -1 0");
        TestEqual(TEXT("Quest dump is hidden in main chat only"),int32(H->FilterPluginChatWindows(Dump,TEXT(""),6)),1);
        TestEqual(TEXT("Other message types remain visible"),int32(H->FilterPluginChatWindows(Dump,TEXT(""),3)),0);
        TestEqual(TEXT("Player messages cannot match server-only filter"),int32(H->FilterPluginChatWindows(Dump,TEXT("Friend"),6)),0);
        TestEqual(TEXT("Unrelated server output remains visible"),int32(H->FilterPluginChatWindows(TEXT("Bonus XP active"),TEXT(""),6)),0);
        auto* Chat=NewObject<UACEUIGameplayBinder>(GI);Chat->Client=C;
        Chat->Canvas=NewObject<UACEUICanvasWidget>(GI);Chat->Canvas->WidgetTree=NewObject<UWidgetTree>(Chat->Canvas);
        Chat->ChatLog=NewObject<UScrollBox>(Chat->Canvas);Chat->MainChatTypeFilter=~uint64(0);Chat->GlobalChatTypeFilter=~uint64(0);
        C->OnChatMessage.Broadcast(Dump,TEXT(""),6);
        Chat->HandleChatMessage(Dump,TEXT(""),6);
        TestEqual(TEXT("Filtered response never creates a visible chat row"),Chat->ChatLog->GetChildrenCount(),0);
        const auto Read=H->PublicSnapshot(*P)->GetArrayField(TEXT("chat_events"));
        TestTrue(TEXT("Hidden response still reaches Lua intact"),Read.Num()==1&&Read[0]->AsObject()->GetStringField(TEXT("raw_text"))==Dump);
        C->OnChatMessage.Broadcast(TEXT("Bonus XP active"),TEXT(""),6);
        Chat->HandleChatMessage(TEXT("Bonus XP active"),TEXT(""),6);
        TestEqual(TEXT("Unrelated server output is drawn normally"),Chat->ChatLog->GetChildrenCount(),1);
        TestFalse(TEXT("Invalid replacement is rejected"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[{"id":"bad","window":5,"contains":"x"}]})")),Error));
        TestEqual(TEXT("Invalid replacement retains active filters"),int32(H->FilterPluginChatWindows(Dump,TEXT(""),6)),1);
        P->ChatFilters[0].Expires=FPlatformTime::Seconds()-1;
        TestEqual(TEXT("Expired filters stop hiding immediately"),int32(H->FilterPluginChatWindows(Dump,TEXT(""),6)),0);
        H->ApplyPublicOutput(*P,Output,Error);H->Stop(P->Id);
        TestTrue(TEXT("Stopping removes every filter owned by that plugin"),P->ChatFilters.IsEmpty());H->Start(P->Id);
        H->ApplyPublicOutput(*P,Output,Error);Session.PlayerGuid++;
        TestEqual(TEXT("Previous character filters cannot hide current chat"),int32(H->FilterPluginChatWindows(Dump,TEXT(""),6)),0);
        H->UpdateCompanionChatContext();TestTrue(TEXT("Character transition clears filter registrations"),P->ChatFilters.IsEmpty());Session.PlayerGuid--;H->UpdateCompanionChatContext();
        H->ApplyPublicOutput(*P,Output,Error);
        TestTrue(TEXT("Explicit empty list clears filters"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[]})")),Error)&&P->ChatFilters.IsEmpty());
        for(const TCHAR* Bad:{TEXT(R"({"chat_filters":[{"id":"x"}]})"),TEXT(R"({"chat_filters":[{"id":"x","contains":"a","seconds":301}]})"),TEXT(R"({"chat_filters":[{"id":"x","contains":"a"},{"id":"x","contains":"b"}]})")})
            TestFalse(TEXT("Malformed or unbounded display rules rejected"),H->ApplyPublicOutput(*P,ParseAPI(Bad),Error));
        TestTrue(TEXT("Literal exact/prefix filters accepted"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[{"id":"bonus","prefix":"BONUS","exact":"Bonus active","window":4,"case_sensitive":false}]})")),Error));
        TestEqual(TEXT("Extra window mask and case-insensitive conjunction work"),int32(H->FilterPluginChatWindows(TEXT("Bonus active"),TEXT(""),6)),16);
        TestEqual(TEXT("Partial exact matches do not hide other lines"),int32(H->FilterPluginChatWindows(TEXT("Bonus active tomorrow"),TEXT(""),6)),0);
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[]})")),Error);
    }
    {
        const FString Body=TEXT("return function() return {} end");
        const FString AtLimit=Body+FString::ChrN(FACEPluginVM::CompanionSourceLimit-Body.Len(),TEXT(' '));
        FString LoadError;
        FString ShippedPolicy;
        const auto PolicyPath=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua");
        if(!FFileHelper::LoadFileToString(ShippedPolicy,*PolicyPath)){AddError(TEXT("Missing shipped UCM policy"));return false;}
        FACEPluginVM BuiltIn,Modified;
        TestTrue(TEXT("Current bundled UCM loads through the standard policy entry point"),BuiltIn.Load(ShippedPolicy,LoadError));
        FString Changed=ShippedPolicy+TEXT("\n-- customized policy");
        if(Changed.Len()<=FACEPluginVM::StandardSourceLimit)
            Changed+=FString::ChrN(FACEPluginVM::StandardSourceLimit+1-Changed.Len(),TEXT(' '));
        TestFalse(TEXT("Customized oversized UCM uses the standard limit"),Modified.Load(Changed,LoadError));
        FACEPluginVM Companion,Standard,TooLarge;
        TestTrue(TEXT("1 MiB companion loads"),Companion.Load(AtLimit,LoadError,FString(),FACEPluginVM::CompanionSourceLimit));
        TestFalse(TEXT("Standard VM retains its source limit"),Standard.Load(AtLimit,LoadError));
        TestFalse(TEXT("Oversize companion rejected"),TooLarge.Load(AtLimit+TEXT(" "),LoadError,FString(),FACEPluginVM::CompanionSourceLimit));
    }
    FACEPluginVM Presentation;
    {
        FACEPluginVM Reader;TSharedPtr<FJsonObject> Rules;
        TestTrue(TEXT("Subscription script loads"),Reader.Load(TEXT("return function() return {chat_subscriptions={{id='kills',prefix='You have killed',sender_type='server'}}} end"),Error));
        TestTrue(TEXT("Subscriptions survive Lua output decoding"),Reader.Step(Snapshot,P->Profile,Rules,Error)&&Rules->HasField(TEXT("chat_subscriptions")));
        TestTrue(TEXT("Native delivery subscription installs"),H->ApplyPublicOutput(*P,Rules,Error));
        for(int32 I=0;I<4000;++I)C->OnChatMessage.Broadcast(TEXT("Combat spam"),TEXT(""),6);
        C->OnChatMessage.Broadcast(TEXT("You have killed 3 rats."),TEXT(""),6);
        TestEqual(TEXT("Irrelevant burst never enters the plugin inbox"),P->ChatInbox.Num(),1);
        H->ApplyPublicOutput(*P,Rules,Error);
        const auto Batch=H->PublicSnapshot(*P);
        TestEqual(TEXT("A repeated registration keeps pending relevant messages"),Batch->GetArrayField(TEXT("chat_events")).Num(),1);
        TestEqual(TEXT("Kill information arrives in the first callback after combat spam"),Batch->GetArrayField(TEXT("chat_events"))[0]->AsObject()->GetStringField(TEXT("raw_text")),FString(TEXT("You have killed 3 rats.")));
        TestFalse(TEXT("No unrelated catch-up pages remain"),Batch->GetBoolField(TEXT("chat_more")));
        P->SelectiveChat=false;P->ChatSubscriptions.Reset();
        TestTrue(TEXT("Pre-display pattern routing accepted"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[{"id":"solves","pattern":"^You (have |)killed [0-9]+","sender_type":"server","action":"show","window":2,"color":"#FF8800"}]})")),Error));
        auto Style=H->PresentPluginChat(TEXT("You have killed 3 rats."),TEXT(""),6);
        TestEqual(TEXT("Matching line forces only the requested window"),int32(Style.Forced),4);
        TestTrue(TEXT("Matching line has its requested color before display"),Style.Colors.Contains(2)&&Style.Colors[2].Equals(FLinearColor(FColor(255,136,0))));
        TestEqual(TEXT("A player cannot impersonate a server sender rule"),int32(H->PresentPluginChat(TEXT("You have killed 3 rats."),TEXT("Test character"),6).Forced),0);
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[]})")),Error);
        P->Permissions.Add(TEXT("data"));P->PluginEvents.Reset();
        H->ObserveItemUse(Rat.Guid,0);H->ObserveUseDone(0);
        TestEqual(TEXT("Use requests and completions are separate events"),P->PluginEvents.Num(),2);
        TestEqual(TEXT("Use event includes the target GUID"),P->PluginEvents[0]->AsObject()->GetNumberField(TEXT("target")),double(Rat.Guid));
        TestEqual(TEXT("Completion carries the action serial"),P->PluginEvents[1]->AsObject()->GetNumberField(TEXT("action_serial")),double(H->ActionSerial));
        TestEqual(TEXT("Policy keeps correlated completed item receipt"),H->ActionOutcomes.Last()->AsObject()->GetNumberField(TEXT("source")),double(Rat.Guid));
        TestEqual(TEXT("Completion retains request time for late-reply isolation"),H->ActionOutcomes.Last()->AsObject()->GetNumberField(TEXT("requested_at")),P->PluginEvents[0]->AsObject()->GetNumberField(TEXT("time")));
        const auto ReceiptSnapshot=H->PublicSnapshot(*P);
        TestEqual(TEXT("Full policy snapshot exposes the same completed action"),ReceiptSnapshot->GetArrayField(TEXT("action_events")).Last()->AsObject()->GetNumberField(TEXT("action_serial")),double(H->ActionSerial));
        P->PluginEvents.Reset();
    }
    TestTrue(TEXT("Lua presentation script loads"),Presentation.Load(TEXT("return function() return {presentation={title='Quest Tracker - 12 kills',icon='active.png',window={opacity=0.35,pinned=true}}} end"),Error));
    TestTrue(TEXT("Lua decoder exposes presentation output"),Presentation.Step(Snapshot,P->Profile,Output,Error));
    TestTrue(TEXT("Lua presentation applies"),Output&&H->ApplyPublicOutput(*P,Output,Error));
    TestEqual(TEXT("Lua overrides the title"),P->DisplayTitle(),FString(TEXT("Quest Tracker - 12 kills")));
    TestEqual(TEXT("Lua overrides the toolbar icon"),P->DisplayIcon(),FString(TEXT("active.png")));
    TestEqual(TEXT("Lua supplies window opacity"),H->GetPluginWindowOpacity(P->Id),.35f);
    TestTrue(TEXT("Lua can request a pinned window"),H->IsPluginWindowPinned(P->Id));
    H->SetPluginWindowOpacity(P->Id,.6f);H->SetPluginWindowPinned(P->Id,false);
    TestEqual(TEXT("Player opacity overrides plugin request"),H->GetPluginWindowOpacity(P->Id),.6f);
    TestFalse(TEXT("Player can unpin a plugin-pinned window"),H->IsPluginWindowPinned(P->Id));
    H->SetPluginWindowOpacity(FString(),.2f);H->SetPluginOpacityGlobal(true);
    TestEqual(TEXT("Global override wins over user and plugin values"),H->GetPluginWindowOpacity(P->Id),.2f);
    H->SetPluginOpacityGlobal(false);H->ResetPluginWindowOpacity(P->Id);
    TestEqual(TEXT("Clearing override restores plugin opacity"),H->GetPluginWindowOpacity(P->Id),.35f);
    for(const TCHAR* Invalid:{TEXT(R"({"presentation":{"window":{"opacity":2}}})"),TEXT(R"({"presentation":{"window":{"opacity":-0.1}}})"),
        TEXT(R"({"presentation":{"window":{"pinned":"yes"}}})"),TEXT(R"({"presentation":{"window":{"width":10}}})")})
        TestFalse(TEXT("Invalid window requests are rejected"),H->ApplyPublicOutput(*P,ParseAPI(Invalid),Error));
    TestEqual(TEXT("Rejected appearance preserves previous output"),H->GetPluginWindowOpacity(P->Id),.35f);
    H->SetPluginWindowOpacity(FString(),1.f);
    TestTrue(TEXT("Other outputs retain presentation"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"status":"Counting"})")),Error));
    TestEqual(TEXT("Omitted presentation is unchanged"),P->DisplayTitle(),FString(TEXT("Quest Tracker - 12 kills")));
    TestFalse(TEXT("Icon path traversal refused"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"title":"Bad","icon":"../secret.png"}})")),Error));
    TestEqual(TEXT("Invalid presentation is atomic"),P->DisplayTitle(),FString(TEXT("Quest Tracker - 12 kills")));
    P->Permissions.Remove(TEXT("ui"));
    TestFalse(TEXT("Runtime presentation requires UI permission"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"title":"Bad"}})")),Error));P->Permissions.Add(TEXT("ui"));
    TestTrue(TEXT("Empty presentation script loads"),Presentation.Load(TEXT("return function() return {presentation={}} end"),Error));
    TestTrue(TEXT("Empty Lua presentation remains an object"),Presentation.Step(Snapshot,P->Profile,Output,Error));
    TestTrue(TEXT("Empty presentation restores manifest defaults"),Output&&H->ApplyPublicOutput(*P,Output,Error));
    TestEqual(TEXT("Default title restored"),P->DisplayTitle(),FString(TEXT("Quest Tracker")));
    IFileManager::Get().MakeDirectory(*(Installed/TEXT("images")),true);
    TArray<FColor> IconPixels;IconPixels.Init(FColor(240,170,35),32*16);TArray64<uint8> IconPng;
    FImageUtils::PNGCompressImageArray(32,16,IconPixels,IconPng);FFileHelper::SaveArrayToFile(IconPng,*(Installed/TEXT("images/tracker.png")));
    P->Images=MakeShared<FACEPluginImageCache>();auto* IconTexture=P->Images->Load(P->Directory,P->DisplayIcon());
    TestTrue(TEXT("Plugin PNG loads with original proportions"),IconTexture&&IconTexture->GetSizeX()==32&&IconTexture->GetSizeY()==16);
    TestTrue(TEXT("Toolbar and UI share decoded textures"),IconTexture&&P->Images->Load(P->Directory,P->DisplayIcon())==IconTexture);
    TestNull(TEXT("Missing icon falls back without breaking plugin"),P->Images->Load(P->Directory,TEXT("missing.png")));
    TestNull(TEXT("Windows alternate streams cannot be icon paths"),P->Images->Load(P->Directory,TEXT("tracker.png:evil.png")));
    Error.Reset();
    const auto UI=ParseAPI(TEXT(R"JSON({"state":{"kills":12},"ui":[
      {"id":"title","text":"Kill tasks & automation","size":24,"bold":true},
      {"id":"tabs","type":"tabs","children":[{"id":"tracker","type":"column","text":"Tracker","children":[
        {"id":"progress","type":"progress","text":"Red Rat: 12 / 50","value":0.24,"color":"green"},
        {"id":"settings","type":"section","text":"Hunting preferences","children":[
          {"id":"combat","type":"checkbox","text":"Combat enabled","value":true},
          {"id":"range","type":"slider","text":"Acquisition range (metres)","min":0,"max":240,"step":5,"value":60},
          {"id":"count","type":"number","text":"Task goal","min":1,"max":1000,"value":50},
          {"id":"filter","type":"input","text":"Monster name","value":"Red Rat","live":true},
          {"id":"mode","type":"select","text":"Strategy","value":"Automatic","options":["Automatic","Melee","Magic"]}]},
        {"id":"buttons","type":"row","children":[{"id":"rat","type":"button","text":"Select Red Rat","action":"select","target":12},{"id":"refresh","type":"button","text":"Refresh tasks"}]}]},
        {"id":"library","type":"column","text":"Profiles","children":[{"id":"note","text":"Named routes, loot rules and settings are reusable."}]}]}]})JSON"));
    TestTrue(TEXT("All structured controls validate"),H->ApplyPublicOutput(*P,UI,Error));
    const auto Graphics=ParseAPI(TEXT(R"({"ui":[{"id":"layers","type":"overlay","width":220,"height":100,"children":[{"id":"art","type":"image","asset":"tracker.png","width":220,"height":100,"effect":"pulse","period":2,"min_opacity":0.4,"glow":2},{"id":"gauge","type":"progress","value":0.65,"text":"65 / 100","align":"center","outline":1,"clickable":true}]}]})"));
    TestTrue(TEXT("Layered graphics and native effects validate"),H->ApplyPublicOutput(*P,Graphics,Error));
    TestTrue(TEXT("Clicking a gauge delivers a normal click event"),H->ClickPluginRow(P->Id,TEXT("gauge"))&&P->PluginEvents.Last()->AsObject()->GetStringField(TEXT("id"))==TEXT("gauge"));
    TestFalse(TEXT("Zero-period animations are rejected"),H->ValidatePluginUI(ParseAPI(TEXT(R"({"ui":[{"id":"bad","effect":"rotate","period":0}]})"))->GetArrayField(TEXT("ui")),Error));
    const auto Appearance=ParseAPI(TEXT(R"({"ui":[{"id":"tint","type":"color","text":"Plate tint","value":"#12345678"},{"id":"preview","type":"text","text":"Preview","scale":1.5,"offset_x":-20,"offset_y":30}]})"));
    TestTrue(TEXT("Color picker and presentation controls validate"),H->ApplyPublicOutput(*P,Appearance,Error));
    TestTrue(TEXT("Color change accepts a six-digit value"),H->ChangePluginControl(P->Id,TEXT("tint"),MakeShared<FJsonValueString>(TEXT("#AbCdEf"))));
    TestEqual(TEXT("Color event returns canonical RGBA"),P->PluginEvents.Last()->AsObject()->GetStringField(TEXT("value")),FString(TEXT("#ABCDEFFF")));
    TestTrue(TEXT("Color change preserves opacity"),H->ChangePluginControl(P->Id,TEXT("tint"),MakeShared<FJsonValueString>(TEXT("#12345678"))));
    TestEqual(TEXT("RGBA round trip is exact"),P->PluginEvents.Last()->AsObject()->GetStringField(TEXT("value")),FString(TEXT("#12345678")));
    const int32 BeforeInvalidColor=P->PluginEvents.Num();
    TestFalse(TEXT("Malformed color cannot emit a change event"),H->ChangePluginControl(P->Id,TEXT("tint"),MakeShared<FJsonValueString>(TEXT("#GG112233"))));
    TestEqual(TEXT("Bad color leaves event queue untouched"),P->PluginEvents.Num(),BeforeInvalidColor);
    for(const TCHAR* Bad:{TEXT(R"({"ui":[{"id":"bad","type":"color","value":"#12345G"}]})"),
        TEXT(R"({"ui":[{"id":"bad","type":"color","value":42}]})"),TEXT(R"({"ui":[{"id":"bad","scale":0}]})"),
        TEXT(R"({"ui":[{"id":"bad","offset_y":2049}]})"),TEXT(R"({"ui":[{"id":"bad","scale":"large"}]})"),
        TEXT(R"({"ui":[{"id":"bad","type":"row","valign":"middle","children":[]}]})")})
        TestFalse(TEXT("Invalid appearance controls are rejected"),H->ValidatePluginUI(ParseAPI(Bad)->GetArrayField(TEXT("ui")),Error));
    for(const TCHAR* Align:{TEXT("top"),TEXT("center"),TEXT("bottom")})
        TestTrue(FString::Printf(TEXT("Row valign %s is accepted"),Align),H->ValidatePluginUI(ParseAPI(*FString::Printf(TEXT(R"({"ui":[{"id":"r","type":"row","valign":"%s","children":[{"id":"t","text":"x"}]}]})"),Align))->GetArrayField(TEXT("ui")),Error));
    {
        FACEWorldObject Pack;Pack.Guid=501;Pack.Name=TEXT("Pack");Pack.ContainerId=Session.PlayerGuid;
        FACEWorldObject Item;Item.Guid=502;Item.Name=TEXT("Inside pack");Item.ContainerId=Pack.Guid;
        FACEWorldObject Chest;Chest.Guid=503;Chest.Name=TEXT("Chest");
        Session.WorldObjects.Add(Pack.Guid,Pack);Session.WorldObjects.Add(Item.Guid,Item);Session.WorldObjects.Add(Chest.Guid,Chest);
        auto* Sockets=ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);auto Address=Sockets->CreateInternetAddr();bool AddressValid=false;
        Address->SetIp(TEXT("127.0.0.1"),AddressValid);Address->SetPort(0);
        auto* Receiver=Sockets->CreateSocket(NAME_DGram,TEXT("Container selection receiver"),false);
        if(!Receiver||!Receiver->Bind(*Address))return false;Receiver->GetAddress(*Address);
        Session.SocketC2S=Sockets->CreateSocket(NAME_DGram,TEXT("Container selection sender"),false);
        Session.ServerC2SAddr=Address;Session.IssacClient=MakeUnique<FACEIsaac>(123u);Session.CachedC2SPackets.Reset();
        ON_SCOPE_EXIT {Receiver->Close();Sockets->DestroySocket(Receiver);if(Session.SocketC2S){Session.SocketC2S->Close();Sockets->DestroySocket(Session.SocketC2S);Session.SocketC2S=nullptr;}Session.IssacClient.Reset();Session.CachedC2SPackets.Reset();};
        auto Select=[&](const TCHAR* Json){return H->CompanionAction(*P,ParseAPI(Json),Error);};
        TestTrue(TEXT("Select item reaches a nested owned pack"),Select(TEXT(R"({"action":"select_item","target":502,"container":501})")));
        TestEqual(TEXT("Container item is selected"),C->GetSelectedObject().Guid,502);
        TestTrue(TEXT("Select item button accepted through API"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"ui":[{"id":"item_select","type":"button","action":"select_item","target":502,"container":501}]})")),Error));
        TestTrue(TEXT("Select item button executes and reports success"),H->ClickPluginRow(P->Id,TEXT("item_select"))&&P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        TestTrue(TEXT("Automation can return select_item directly"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"action":"select_item","target":502,"container":501})")),Error));
        TestFalse(TEXT("Wrong direct container is rejected"),Select(TEXT(R"({"action":"select_item","target":502,"container":503})")));
        Session.WorldObjects[Item.Guid].ContainerId=Chest.Guid;Session.OpenExternalContainerGuid=Chest.Guid;
        TestTrue(TEXT("Select item reaches the currently open chest"),Select(TEXT(R"({"action":"select_item","target":502,"container":503})")));
        TestTrue(TEXT("Existing select also supports an open external container"),Select(TEXT(R"({"action":"select","target":502})")));
        Session.ContainerContents.Add(Chest.Guid,{});
        TestFalse(TEXT("Server contents removal overrides stale item containment"),Select(TEXT(R"({"action":"select_item","target":502})")));
        Session.ContainerContents.Remove(Chest.Guid);Session.OpenExternalContainerGuid=0;
        TestFalse(TEXT("Closed chest items cannot be selected"),Select(TEXT(R"({"action":"select_item","target":502})")));
        TestFalse(TEXT("World creatures are not container items"),Select(TEXT(R"({"action":"select_item","target":12})")));
        Session.WorldObjects[Item.Guid].ContainerId=Pack.Guid;Session.WorldObjects[Pack.Guid].ContainerId=Item.Guid;
        TestFalse(TEXT("Cyclic containment is rejected"),Select(TEXT(R"({"action":"select_item","target":502})")));
        TestTrue(TEXT("Selection query packets were captured"),!Session.CachedC2SPackets.IsEmpty());
        for(const auto& Packet:Session.CachedC2SPackets)
        {
            FACEBinaryReader Reader(Packet.Value.Payload);Reader.Skip(24);const auto Action=Reader.ReadUInt32();
            TestTrue(TEXT("Selection sends only meter queries, never use/move/attack"),Action==ACEGameAction::QueryHealth||Action==ACEGameAction::QueryItemMana);
        }
        auto* PC=W->SpawnActor<AACEPlayerController>();auto* Local=NewObject<ULocalPlayer>(GEngine);
        GI->AddLocalPlayer(Local,FPlatformUserId::CreateFromInternalId(0));PC->SetPlayer(Local);
        ON_SCOPE_EXIT {GI->RemoveLocalPlayer(Local);PC->Destroy();P->ActivityFailure.Reset();P->NextAction=0;};
        Pack.ItemsCapacity=2;Pack.ObjectDescriptionFlags=ACEObjectDescFlag::Openable;
        Chest.ItemsCapacity=-1;Chest.ContainersCapacity=2;Chest.ObjectDescriptionFlags=ACEObjectDescFlag::Openable;
        FACEWorldObject StorageBag=Pack;StorageBag.Guid=int32(0xF0000504);StorageBag.ContainerId=Chest.Guid;
        FACEWorldObject Stack=Item;Stack.Guid=505;Stack.ContainerId=StorageBag.Guid;Stack.PlacementPosition=0;
        Stack.WeenieClassId=Item.WeenieClassId=42;Stack.MaxStackSize=Item.MaxStackSize=100;Stack.StackSize=10;Item.StackSize=2;
        for(const auto& O:{Pack,Chest,StorageBag,Stack,Item})Session.WorldObjects.Add(O.Guid,O);
        Session.OpenExternalContainerGuid=Chest.Guid;
        auto List=[&](int32 Container,int32 Child,int32 Type)
        {
            FACEContainerItemRef Ref;Ref.ItemGuid=Child;Ref.ContainerType=Type;Session.ContainerContents.Add(Container,{Ref});
        };
        List(Chest.Guid,StorageBag.Guid,1);List(StorageBag.Guid,Stack.Guid,0);
        const auto Storage=H->PublicSnapshot(*P);
        TestEqual(TEXT("Direct storage list contains just the side pack"),Storage->GetArrayField(TEXT("contents")).Num(),1);
        const auto& Rows=Storage->GetArrayField(TEXT("external_pack_contents"));
        if(TestEqual(TEXT("A two-pane plugin can enumerate the storage pack"),Rows.Num(),1))
        {
            TestEqual(TEXT("Storage item parent preserves unsigned GUID"),Rows[0]->AsObject()->GetNumberField(TEXT("container")),double(uint32(StorageBag.Guid)));
            TestEqual(TEXT("Storage item has its list placement"),Rows[0]->AsObject()->GetNumberField(TEXT("placement")),0.);
        }
        auto Store=[&](int32 Source,int32 Target,TOptional<double> Placement)
        {
            auto Intent=ParseAPI(TEXT(R"({"action":"store_item"})"));
            Intent->SetNumberField(TEXT("item"),uint32(Source));Intent->SetNumberField(TEXT("target"),uint32(Target));
            if(Placement.IsSet())Intent->SetNumberField(TEXT("placement"),Placement.GetValue());
            P->NextAction=0;P->ActivityFailure.Reset();Session.CachedC2SPackets.Reset();H->Execute(*P,Intent);
        };
        auto CheckMove=[&](int32 Source,int32 Target,TOptional<double> Placement,int32 ExpectedIndex,int32 Type=0)
        {
            Store(Source,Target,Placement);
            if(!TestEqual(TEXT("Pack move emits one request"),Session.CachedC2SPackets.Num(),1))return;
            for(const auto& Packet:Session.CachedC2SPackets)
            {
                FACEBinaryReader R(Packet.Value.Payload);R.Skip(24);
                TestEqual(TEXT("Retail put opcode"),R.ReadUInt32(),ACEGameAction::PutItemInContainer);
                TestEqual(TEXT("Wire source"),R.ReadUInt32(),uint32(Source));
                TestEqual(TEXT("Wire destination"),R.ReadUInt32(),uint32(Target));
                TestEqual(TEXT("Wire insertion index"),R.ReadInt32(),ExpectedIndex);
            }
            FACEBinaryWriter Ack;Ack.WriteUInt32(Source);Ack.WriteUInt32(Target);Ack.WriteInt32(ExpectedIndex);Ack.WriteInt32(Type);
            FACEBinaryReader R(Ack.GetData());Session.HandleInventoryPutObjInContainer(R);
            TestEqual(TEXT("Server receipt puts item in requested container"),Session.WorldObjects[Source].ContainerId,Target);
            TestEqual(TEXT("Server receipt puts item at requested index"),Session.WorldObjects[Source].PlacementPosition,ExpectedIndex);
        };
        CheckMove(Item.Guid,StorageBag.Guid,9.,1); // explicit append bypasses a compatible stack
        CheckMove(Item.Guid,StorageBag.Guid,0.,0); // full pack, same-pack reorder
        CheckMove(Item.Guid,Session.PlayerGuid,0.,0);
        // The login inventory list can precede a new main-pack ObjectCreate.
        List(Session.PlayerGuid,Pack.Guid,1);
        CheckMove(Item.Guid,Chest.Guid,0.,0);
        CheckMove(Item.Guid,Pack.Guid,{},0); // existing AutoCram call shape
        CheckMove(StorageBag.Guid,Session.PlayerGuid,1.,1,1);
        CheckMove(StorageBag.Guid,Chest.Guid,0.,0,1);
        {
            TGuardValue<int32> Full(Session.WorldObjects[StorageBag.Guid].ItemsCapacity,1);
            Store(Item.Guid,StorageBag.Guid,0.);
            TestTrue(TEXT("Explicit insert into a full pack is rejected"),Session.CachedC2SPackets.IsEmpty()&&P->ActivityFailure.IsValid());
            Store(Item.Guid,StorageBag.Guid,{});
            if(TestEqual(TEXT("Whole-stack auto-merge still fits in a full pack"),Session.CachedC2SPackets.Num(),1))
                for(const auto& Packet:Session.CachedC2SPackets)
                {
                    FACEBinaryReader R(Packet.Value.Payload);R.Skip(24);
                    TestEqual(TEXT("Retail merge opcode"),R.ReadUInt32(),ACEGameAction::StackableMerge);
                    R.ReadUInt32();TestEqual(TEXT("Merge stays in open storage"),R.ReadUInt32(),uint32(Stack.Guid));
                }
            Session.RejectStackMerge(Item.Guid);
        }
        auto Reject=[&](int32 Source,int32 Target,double Placement)
        {
            Store(Source,Target,Placement);
            TestTrue(TEXT("Rejected pack move reports failure without sending"),Session.CachedC2SPackets.IsEmpty()&&P->ActivityFailure.IsValid());
        };
        Reject(Item.Guid,Pack.Guid,-1);Reject(Item.Guid,Pack.Guid,.5);Reject(Chest.Guid,Pack.Guid,0);
        Reject(StorageBag.Guid,StorageBag.Guid,0);Reject(StorageBag.Guid,Pack.Guid,0);
        {
            TGuardValue<int32> Locked(Session.WorldObjects[StorageBag.Guid].ObjectDescriptionFlags,0);
            Reject(Item.Guid,StorageBag.Guid,0);
        }
        {
            TGuardValue<int32> OtherViewer(Session.OpenExternalContainerGuid,999);
            Reject(Item.Guid,StorageBag.Guid,0);Reject(Stack.Guid,Session.PlayerGuid,0);
        }
        Session.TradeSelfItems.Add(Pack.Guid);Reject(Item.Guid,StorageBag.Guid,0);Session.TradeSelfItems.Remove(Pack.Guid);
        Session.ContainerContents[Chest.Guid].Reset();Reject(Item.Guid,StorageBag.Guid,0);Reject(Stack.Guid,Pack.Guid,0);
        const auto Refreshed=H->PublicSnapshot(*P);
        TestTrue(TEXT("Refreshed chest hides stale bag and its contents"),Refreshed->GetArrayField(TEXT("contents")).IsEmpty()&&Refreshed->GetArrayField(TEXT("external_pack_contents")).IsEmpty());
        List(Chest.Guid,StorageBag.Guid,1);
        Session.ClearContainerContents(Chest.Guid);Reject(Stack.Guid,Session.PlayerGuid,0);Reject(Item.Guid,StorageBag.Guid,0);
        TestTrue(TEXT("Closing storage removes nested rows"),H->PublicSnapshot(*P)->GetArrayField(TEXT("external_pack_contents")).IsEmpty());
        P->Permissions.Remove(TEXT("inventory"));Reject(Item.Guid,Session.PlayerGuid,0);P->Permissions.Add(TEXT("inventory"));
        Session.ContainerContents.Remove(Session.PlayerGuid);
        Session.WorldObjects.Remove(StorageBag.Guid);Session.WorldObjects.Remove(Stack.Guid);
        Session.WorldObjects.Remove(Item.Guid);Session.WorldObjects.Remove(Pack.Guid);Session.WorldObjects.Remove(Chest.Guid);
    }
    {
        FString Source;const FString Example=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("Docs/Plugins/Examples/appearance_controls/main.lua");
        TestTrue(TEXT("Appearance example is distributed with API documentation"),FFileHelper::LoadFileToString(Source,*Example));
        FACEPluginVM VM;TestTrue(TEXT("Appearance example loads in the Lua sandbox"),VM.Load(Source,Error));
        auto Data=ParseAPI(TEXT(R"({"player":1,"selection":{"id":12,"name":"Red Rat","object_type":"creature"},"inventory":[{"id":502,"name":"Pack item","container":501}],"events":[],"state":{}})"));
        TSharedPtr<FJsonObject> Out;
        TestTrue(TEXT("Appearance example builds panel and nameplate controls"),VM.Step(Data,P->Profile,Out,Error));
        if(!Out)return false;
        TestTrue(TEXT("Example UI validates against native schema"),H->ValidatePluginUI(Out->GetArrayField(TEXT("ui")),Error));
        Data->SetArrayField(TEXT("events"),ParseAPI(TEXT(R"({"events":[{"type":"change","id":"color","value":"#12345678"},{"type":"change","id":"scale","value":1.5},{"type":"change","id":"vr_offset_y","value":25},{"type":"change","id":"panel_scale","value":1.2}]})"))->GetArrayField(TEXT("events")));
        if(!TestTrue(TEXT("Example handles changes in the Lua sandbox"),VM.Step(Data,P->Profile,Out,Error))||!Out){AddError(Error);return false;}
        const auto Plate=Out->GetArrayField(TEXT("world_plates"))[0]->AsObject();
        TestEqual(TEXT("User color reaches world plate output"),Plate->GetStringField(TEXT("color")),FString(TEXT("#12345678")));
        TestEqual(TEXT("User scale reaches world plate output"),Plate->GetNumberField(TEXT("scale")),1.5);
        Data->SetObjectField(TEXT("state"),Out->GetObjectField(TEXT("state")));Data->SetArrayField(TEXT("events"),{});
        FACEPluginVM Reloaded;Reloaded.Load(Source,Error);
        if(!TestTrue(TEXT("Example restores saved state after reload"),Reloaded.Step(Data,P->Profile,Out,Error))||!Out){AddError(Error);return false;}
        TestEqual(TEXT("Reload retains independent VR offset"),Out->GetArrayField(TEXT("world_plates"))[0]->AsObject()->GetNumberField(TEXT("vr_offset_y")),25.);
        TestTrue(TEXT("Restored UI still validates"),H->ValidatePluginUI(Out->GetArrayField(TEXT("ui")),Error));
    }
    H->ApplyPublicOutput(*P,UI,Error);
    TestTrue(TEXT("Item icon metadata accepted"),H->ValidatePluginUI(ParseAPI(TEXT(R"({"ui":[{"id":"item","type":"item_icon","icon":100663297,"overlay":0,"underlay":0,"effects":1,"item_type":1}]})"))->GetArrayField(TEXT("ui")),Error));
    TestFalse(TEXT("Item icon metadata cannot wrap negative IDs"),H->ValidatePluginUI(ParseAPI(TEXT(R"({"ui":[{"id":"item","type":"item_icon","effects":-1}]})"))->GetArrayField(TEXT("ui")),Error));
    TestFalse(TEXT("Invalid control mode rejected"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"controls":"invalid"}})")),Error));
    TestFalse(TEXT("Settings visibility must be boolean"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"settings":"false"}})")),Error));
    TestFalse(TEXT("Scroll policy must be boolean"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"scroll":"false"}})")),Error));
    TestFalse(TEXT("Row sizing must be boolean"),H->ValidatePluginUI(ParseAPI(TEXT(R"({"ui":[{"id":"row","type":"row","compact":"yes"}]})"))->GetArrayField(TEXT("ui")),Error));
    TestTrue(TEXT("Nested selection works"),H->ClickPluginRow(P->Id,TEXT("rat")));TestEqual(TEXT("Native target selected"),C->GetSelectedObject().Guid,12);
    TestTrue(TEXT("Checkbox change accepted"),H->ChangePluginControl(P->Id,TEXT("combat"),MakeShared<FJsonValueBoolean>(false)));
    TestTrue(TEXT("Slider snaps and clamps"),H->ChangePluginControl(P->Id,TEXT("range"),MakeShared<FJsonValueNumber>(999)));
    TestEqual(TEXT("Slider event contains clamped value"),P->PluginEvents.Last()->AsObject()->GetNumberField(TEXT("value")),240.);
    TestFalse(TEXT("Unsupported dropdown value refused"),H->ChangePluginControl(P->Id,TEXT("mode"),MakeShared<FJsonValueString>(TEXT("invalid"))));
    TestFalse(TEXT("Wrong control data type refused"),H->ChangePluginControl(P->Id,TEXT("combat"),MakeShared<FJsonValueNumber>(1)));
    TestFalse(TEXT("Duplicate nested IDs refused"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"ui":[{"id":"x","type":"column","children":[{"id":"x","text":"duplicate"}]}]})")),Error));
    H->FlushPluginState(*P);TestTrue(TEXT("Automation state saves independently"),IFileManager::Get().FileExists(*P->StatePath));
    H->Stop(P->Id);H->Start(P->Id);TestEqual(TEXT("Automation state restored"),P->SavedState->GetNumberField(TEXT("kills")),12.);
    H->ApplyPublicOutput(*P,UI,Error);
    auto Request=[&](const TCHAR* Text){P->NextService=0;return H->ApplyPublicOutput(*P,ParseAPI(Text),Error);};
    IFileManager::Get().MakeDirectory(*(Installed/TEXT("data")),true);
    const FString DataFile=FString::ChrN(16383,'a')+TEXT("\u20ac!");
    FFileHelper::SaveStringToFile(DataFile,*(Installed/TEXT("data/table.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    Request(TEXT(R"({"requests":[{"id":"table","service":"resources","operation":"read","name":"table.txt"}]})"));
    const auto Page=P->PluginEvents.Last()->AsObject();
    TestTrue(TEXT("Resource pages end at UTF-8 boundaries"),Page->GetBoolField(TEXT("ok"))&&Page->GetNumberField(TEXT("next_offset"))==16383&&!Page->GetBoolField(TEXT("eof")));
    Request(TEXT(R"({"requests":[{"id":"table2","service":"resources","operation":"read","name":"table.txt","offset":16383}]})"));
    TestTrue(TEXT("Second page retains whole codepoint"),P->PluginEvents.Last()->AsObject()->GetStringField(TEXT("text"))==TEXT("\u20ac!")&&P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("eof")));
    Request(TEXT(R"({"requests":[{"id":"denied","service":"resources","operation":"read","name":"../plugin.json"}]})"));
    TestFalse(TEXT("Packaged resource reads stay in the caller's data folder"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    P->Profile->SetBoolField(TEXT("auto_craft_ammo"),true);
    TestTrue(TEXT("Public crafting planner works with no Auto Craft installation"),H->PublicSnapshot(*P)->HasField(TEXT("crafting")));
    P->Profile->RemoveField(TEXT("auto_craft_ammo"));
    Request(TEXT(R"({"requests":[{"id":"nav","service":"waypoint","operation":"set","coordinates":"42N, 33E"}]})"));
    TestTrue(TEXT("Public navigation sets a standalone HUD target"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"))&&H->ShouldShowWaypointArrow());
    H->ClearWaypoint();
    {
        FACEClientPlugin BarPlugin;
        BarPlugin.Id=TEXT("utilitybelt");BarPlugin.Enabled=true;BarPlugin.Running=true;BarPlugin.Player=Session.PlayerGuid;BarPlugin.VMSession=C->GetSession();
        TGuardValue<decltype(Session.SpellBars)> OriginalBars(Session.SpellBars,Session.SpellBars);
        Session.SpellBars.SetNum(8);Session.SpellBars[0]={10,20,30,0};Session.SpellBars[1]={50,0};
        auto BarRequest=[&](const TCHAR* Fields)
        {
            BarPlugin.NextService=0;BarPlugin.PluginEvents.Reset();
            auto Input=ParseAPI(*FString::Printf(TEXT(R"({"requests":[{"id":"spell","service":"spell_tabs",%s}]})"),Fields));
            H->ApplyPublicOutput(BarPlugin,Input,Error);
            return !BarPlugin.PluginEvents.IsEmpty() && BarPlugin.PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"));
        };
        TestFalse(TEXT("Reading favorites needs data permission"),BarRequest(TEXT(R"("operation":"read")")));
        BarPlugin.Permissions.Add(TEXT("data"));
        if(TestTrue(TEXT("Read all eight favorite bars"),BarRequest(TEXT(R"("operation":"read")"))))
        {
            const auto Read=BarPlugin.PluginEvents.Last()->AsObject()->GetObjectField(TEXT("tabs"));
            TestEqual(TEXT("Return no zero padding"),Read->GetArrayField(TEXT("1")).Num(),3);
            TestEqual(TEXT("Include all eight bars"),Read->Values.Num(),8);
        }
        const TCHAR* Reorder=TEXT(R"("operation":"replace","expected":{"1":"10,20,30"},"desired":{"1":"20,10,30"})");
        TestFalse(TEXT("Editing favorites requires commands"),BarRequest(Reorder));
        BarPlugin.Permissions.Add(TEXT("commands"));
        TestTrue(TEXT("Persist reordered existing favorites"),BarRequest(Reorder));
        TestTrue(TEXT("Exact new favorite order"),Session.GetSpellBar(0)[0]==20 && Session.GetSpellBar(0)[1]==10 && Session.GetSpellBar(0)[2]==30);
        TestFalse(TEXT("Stale replacement cannot replay"),BarRequest(Reorder));
        TestFalse(TEXT("Partial stale clears refuse all changes"),BarRequest(TEXT(R"("operation":"clear","expected":{"1":"20,10,30","2":"999"})")));
        TestTrue(TEXT("Failure preserves both bars"),Session.GetSpellBar(0).Contains(30)&&Session.GetSpellBar(1).Contains(50));
        TestTrue(TEXT("Clear only selected bar"),BarRequest(TEXT(R"("operation":"clear","expected":{"2":"50"})")));
        TestTrue(TEXT("Clear does not touch unrelated favorites"),Session.GetSpellBar(0).Contains(30)&&!Session.GetSpellBar(1).Contains(50));
        BarPlugin.Player++;
        TestFalse(TEXT("Refuse previous character session"),BarRequest(TEXT(R"("operation":"read")")));
    }
    {
        FACEClientPlugin ProfessorPlugin;
        ProfessorPlugin.Id=TEXT("utilitybelt");ProfessorPlugin.Companion=true;ProfessorPlugin.Enabled=true;ProfessorPlugin.Running=true;
        ProfessorPlugin.Player=Session.PlayerGuid;ProfessorPlugin.VMSession=C->GetSession();
        ProfessorPlugin.Permissions.Add(TEXT("say"));
        FACEWorldObject Tutor=Rat;Tutor.Guid=60770;Tutor.Name=TEXT("Professor of Life Magic");Tutor.ObjectDescriptionFlags=0;
        Session.WorldObjects.Add(Tutor.Guid,Tutor);
        auto ProfessorRequest=[&](const TCHAR* Operation)
        {
            ProfessorPlugin.NextService=0;ProfessorPlugin.NextCommand=0;ProfessorPlugin.PluginEvents.Reset();
            auto Input=ParseAPI(*FString::Printf(TEXT(R"({"requests":[{"id":"prof","service":"chat","operation":"%s","school":"Life","level":"2","target":60770,"transaction":4,"context":88}]})"),Operation));
            H->ApplyPublicOutput(ProfessorPlugin,Input,Error);
            return !ProfessorPlugin.PluginEvents.IsEmpty() && ProfessorPlugin.PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"));
        };
        TestFalse(TEXT("Professor direct talk requires commands permission"),ProfessorRequest(TEXT("professor_tell")));
        ProfessorPlugin.Permissions.Add(TEXT("commands"));
        TestFalse(TEXT("No teaching confirmation before a tell"),ProfessorRequest(TEXT("professor_confirm")));
        TestTrue(TEXT("Direct tell targets named nearby NPC"),ProfessorRequest(TEXT("professor_tell")));
        Session.Confirmations.Add({7,88,TEXT("Unrelated prompt")});
        TestFalse(TEXT("Unrelated confirmation ignored"),ProfessorRequest(TEXT("professor_confirm")));
        Session.Confirmations.Last().Prompt=TEXT("I can teach you Life Magic");
        TestTrue(TEXT("Teaching dialog accepted once"),ProfessorRequest(TEXT("professor_confirm")));
        TestFalse(TEXT("Consumed transaction refuses repeat"),ProfessorRequest(TEXT("professor_confirm")));
        Session.Confirmations.RemoveAll([](const FACEConfirmation& D){return D.Context==88;});
        Session.WorldObjects.Remove(Tutor.Guid);
        TestFalse(TEXT("Missing tutor refused"),ProfessorRequest(TEXT("professor_tell")));
    }

    {
        TGuardValue<decltype(P->Permissions)> RestorePermissions(P->Permissions,P->Permissions);
        P->Permissions.AddUnique(TEXT("data"));P->Permissions.AddUnique(TEXT("ui"));
        TGuardValue<bool> RestoreCompanion(P->Companion,true);
        FACEWorldObject Gear;Gear.Guid=60041;Gear.Name=TEXT("Fixture Ring");Gear.WeenieClassId=154;Gear.ContainerId=Player.Guid;
        Session.WorldObjects.Add(Gear.Guid,Gear);
        Request(TEXT(R"({"requests":[{"id":"link","service":"notice","operation":"show","text":"Sell Fixture Ring now","item_link":{"scope":"owned","prefix":"Sell ","name":"Fixture Ring","id":60041,"wcid":154}}]})"));
        const auto& History=C->GetChatHistory();
        if(!TestTrue(TEXT("Plugin item link buffered for HUD reconstruction"),!History.IsEmpty() && History.Last().ItemLink.IsSet()))return false;
        const auto Link=History.Last().ItemLink.GetValue();
        TestEqual(TEXT("Literal display span includes plugin prefix"),Link.Notice.Mid(Link.Begin,Link.Name.Len()),Gear.Name);
        TestTrue(TEXT("Owned identity still selectable"),C->ResolveChatItemLink(Link));
        C->ReceiveChatMessage(Link.Notice,FString(),ACEChatMessageType::Broadcast);
        TestFalse(TEXT("Identical ordinary incoming text cannot gain a link"),History.Last().ItemLink.IsSet());
        Session.WorldObjects[Gear.Guid].WeenieClassId++;
        TestFalse(TEXT("Reused GUID with changed WCID rejected"),C->ResolveChatItemLink(Link));
        Session.WorldObjects.Remove(Gear.Guid);
        TestFalse(TEXT("Removed item is not clickable on replay"),C->ResolveChatItemLink(Link));
    }
    {
        FACEWorldObject Essence;
        Essence.Name=TEXT("Reedshark Essence (2)");
        FACEAppraisalInfo Appraisal;
        Appraisal.bSuccess=true;
        const FString Breeding=TEXT("Sex: Female\nGrowth: Adult\n* Damage: +2 [1]");
        Appraisal.StringProperties.Add(16,FString::ChrN(1200,TEXT('x'))+TEXT("\n")+Breeding);
        FJsonObject Row;
        H->AddObjectProperties(Row,Essence,&Appraisal);
        TestEqual(TEXT("Essence preserves complete trailing breeding lines"),Row.GetStringField(TEXT("pet_breeding_text")),Breeding);
        TestEqual(TEXT("Long description arrives complete"),Row.GetObjectField(TEXT("string_properties"))->GetStringField(TEXT("16")),*Appraisal.StringProperties.Find(16));
        Appraisal.StringProperties.Add(16,FString::ChrN(9000,TEXT('y')));
        FJsonObject Capped;
        H->AddObjectProperties(Capped,Essence,&Appraisal);
        TestEqual(TEXT("Appraisal strings stop at 8,192 characters"),Capped.GetObjectField(TEXT("string_properties"))->GetStringField(TEXT("16")).Len(),8192);
    }
    {
        TGuardValue<decltype(P->Permissions)> RestorePermissions(P->Permissions,P->Permissions);
        P->Permissions.Add(TEXT("profiles"));
        const FString Library=H->UserDirectory()/TEXT("Profiles")/P->Id/TEXT("Library/LargeFixture");
        IFileManager::Get().MakeDirectory(*Library,true);
        for(int Index=0;Index<257;++Index)
        {
            const FString Filename=FString::Printf(TEXT("profile%03d.json"),Index);
            if(!FFileHelper::SaveStringToFile(TEXT("{}"),*(Library/Filename)))return false;
        }
        Request(TEXT(R"({"requests":[{"id":"beyond","service":"profiles","operation":"list","group":"LargeFixture","name":"profile256"}]})"));
        const auto Result=P->PluginEvents.Last()->AsObject();
        TestTrue(TEXT("Exact shared profile exists beyond list cap"),Result->GetBoolField(TEXT("exists")));
        TestEqual(TEXT("Profile list remains bounded"),Result->GetArrayField(TEXT("names")).Num(),256);
        Request(TEXT(R"({"requests":[{"id":"absent","service":"profiles","operation":"list","group":"LargeFixture","name":"missing"}]})"));
        TestFalse(TEXT("Missing shared profile is reported"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("exists")));
    }
    {
        TGuardValue<decltype(P->Permissions)> RestorePermissions(P->Permissions,P->Permissions);
        const TCHAR* Append=TEXT(R"({"requests":[{"id":"chat","service":"log","operation":"append_chat","lines":["one","two"]}]})");
        P->Permissions.Add(TEXT("chat"));
        P->Permissions.Add(TEXT("state"));
        Request(Append);
        if(!TestTrue(TEXT("Chat batch appended"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"))))return false;
        Request(TEXT(R"({"requests":[{"id":"bad","service":"log","operation":"append_chat","lines":["partial","invalid\nline"]}]})"));
        TestFalse(TEXT("Reject multiline batch"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        P->Permissions.Remove(TEXT("state"));
        Request(Append);
        TestFalse(TEXT("Missing state permission rejects append"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        FString Logged;
        const FString File=H->UserDirectory()/TEXT("Logs")/P->Id/FPaths::GetBaseFilename(P->StatePath)/TEXT("chat.txt");
        TestTrue(TEXT("Character log exists"),FFileHelper::LoadFileToString(Logged,*File));
        TestEqual(TEXT("Rejected batches preserve prior contents"),Logged,FString(TEXT("one") LINE_TERMINATOR TEXT("two") LINE_TERMINATOR));
    }
    {
        // Upstream runs this fixture with no official plugins installed; stand in a
        // bare UCM entry for the UB settings reads and remove it afterwards.
        TSharedPtr<FACEClientPlugin> UCM=H->Find(TEXT("ucm"));const bool bTempUCM=!UCM.IsValid();
        if(bTempUCM){UCM=MakeShared<FACEClientPlugin>();UCM->Id=TEXT("ucm");UCM->Profile=MakeShared<FJsonObject>();H->Plugins.Add(UCM);}
        ON_SCOPE_EXIT{if(bTempUCM)H->Plugins.Remove(UCM);};
        if(!TestTrue(TEXT("UCM exists for meta control requests"),UCM.IsValid()))return false;
        TGuardValue<bool> Enabled(UCM->Enabled,true),Running(UCM->Running,true);
        TGuardValue<decltype(UCM->MetaViews)> Views(UCM->MetaViews,{});
        TGuardValue<decltype(UCM->PluginEvents)> Events(UCM->PluginEvents,{});
        TGuardValue<decltype(P->Permissions)> Permissions(P->Permissions,P->Permissions);
        TGuardValue<decltype(P->SnapshotFields)> Fields(P->SnapshotFields,P->SnapshotFields);
        P->SnapshotFields.Add(TEXT("ucm_meta_views"));
        P->Permissions.Add(TEXT("ui"));
        auto Duplicate=ParseAPI(TEXT(R"({"meta_views":[{"name":"View","title":"Window","controls":[{"name":"go","type":"button","text":"Run","control_index":1,"private_action":"secret"},{"name":"go","type":"button","text":"Second","control_index":2}]}]})"));
        if(!TestTrue(TEXT("Duplicate retail names with distinct source positions are valid"),H->ApplyPublicOutput(*UCM,Duplicate,Error)))return false;
        auto Invalid=ParseAPI(TEXT(R"({"meta_views":[{"name":"View","controls":[{"name":"go","control_index":1},{"name":"go","control_index":1}]}]})"));
        TestFalse(TEXT("A control cannot claim another button's source position"),H->ApplyPublicOutput(*UCM,Invalid,Error));

        auto MetaViewSnapshot=H->PublicSnapshot(*P);
        const auto Entries=MetaViewSnapshot->GetArrayField(TEXT("ucm_meta_views"));
        if(!TestEqual(TEXT("Visible shared meta view count"),Entries.Num(),1))return false;
        const auto Button=Entries[0]->AsObject()->GetArrayField(TEXT("controls"))[0]->AsObject();
        TestFalse(TEXT("Snapshot excludes executable metadata"),Button->HasField(TEXT("private_action")));
        const TCHAR* Change=TEXT(R"({"requests":[{"id":"edit","service":"meta_view_control","operation":"label","view":"View","control":"go","value":"Ready"}]})");
        Request(Change);
        if(!TestTrue(TEXT("Named label change accepted"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"))))return false;
        TestEqual(TEXT("UCM alone receives meta edit"),UCM->PluginEvents.Last()->AsObject()->GetStringField(TEXT("type")),FString(TEXT("meta_view_edit")));
        TestEqual(TEXT("Edit value retained"),UCM->PluginEvents.Last()->AsObject()->GetStringField(TEXT("value")),FString(TEXT("Ready")));
        Request(TEXT(R"({"requests":[{"id":"bad","service":"meta_view_control","operation":"visible","view":"View","control":"go","value":"false"}]})"));
        TestFalse(TEXT("Visibility must be boolean"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        Request(TEXT(R"({"requests":[{"id":"stale","service":"meta_view_control","operation":"visible","view":"view","control":"go","value":true}]})"));
        TestFalse(TEXT("Stale or differently cased target rejected"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        P->Permissions.Remove(TEXT("ui"));Request(Change);
        TestFalse(TEXT("UI permission required for control edits"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        TestFalse(TEXT("UI permission required for view snapshot"),H->PublicSnapshot(*P)->HasField(TEXT("ucm_meta_views")));
        TestEqual(TEXT("Rejected edits do not reach UCM"),UCM->PluginEvents.Num(),1);
    }
    {
        // Upstream runs this fixture with no official plugins installed; stand in a
        // bare UCM entry for the UB settings reads and remove it afterwards.
        TSharedPtr<FACEClientPlugin> UCM=H->Find(TEXT("ucm"));const bool bTempUCM=!UCM.IsValid();
        if(bTempUCM){UCM=MakeShared<FACEClientPlugin>();UCM->Id=TEXT("ucm");UCM->Profile=MakeShared<FJsonObject>();H->Plugins.Add(UCM);}
        ON_SCOPE_EXIT{if(bTempUCM)H->Plugins.Remove(UCM);};
        if(!TestTrue(TEXT("UCM exists for active loot profile requests"),UCM.IsValid()))return false;
        TGuardValue<decltype(UCM->Profile)> RestoreProfile(UCM->Profile,MakeShared<FJsonObject>());
        TGuardValue<decltype(P->Permissions)> RestorePermissions(P->Permissions,P->Permissions);
        P->Permissions.Add(TEXT("profiles"));
        TArray<TSharedPtr<FJsonValue>> Rules;
        for(int32 Index=0;Index<9;++Index)
        {
            auto Rule=MakeShared<FJsonObject>();
            Rule->SetStringField(TEXT("label"),FString::FromInt(Index));
            Rules.Add(MakeShared<FJsonValueObject>(Rule));
        }
        UCM->Profile->SetArrayField(TEXT("loot_rules"),Rules);
        Request(TEXT(R"({"requests":[{"id":"first","service":"import","operation":"active_loot_rules"}]})"));
        const auto First=P->PluginEvents.Last()->AsObject();
        if(!TestTrue(TEXT("First loot page succeeds"),First->GetBoolField(TEXT("ok"))))return false;
        const auto Data=First->GetObjectField(TEXT("data"));
        TestEqual(TEXT("Loot page has eight rules"),Data->GetArrayField(TEXT("loot_rules")).Num(),8);
        const FString Next=FString::Printf(TEXT(R"({"requests":[{"id":"next","service":"import","operation":"active_loot_rules","offset":8,"revision":"%s"}]})"),*Data->GetStringField(TEXT("revision")));
        Request(*Next);
        const auto Second=P->PluginEvents.Last()->AsObject();
        if(!TestTrue(TEXT("Same revision permits continuation"),Second->GetBoolField(TEXT("ok"))))return false;
        const auto& Tail=Second->GetObjectField(TEXT("data"))->GetArrayField(TEXT("loot_rules"));
        if(!TestEqual(TEXT("Last page has one rule"),Tail.Num(),1))return false;
        TestEqual(TEXT("Last rule retains profile order"),Tail[0]->AsObject()->GetStringField(TEXT("label")),FString(TEXT("8")));
        Rules[0]->AsObject()->SetStringField(TEXT("label"),TEXT("Edited"));
        Request(*Next);
        TestFalse(TEXT("An in-place edit invalidates an outstanding page revision"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    }
    {
        TGuardValue<decltype(P->Permissions)> RestorePermissions(P->Permissions,P->Permissions);
        P->Permissions.Remove(TEXT("data"));
        constexpr auto CountRequest=TEXT(R"({"requests":[{"id":"counts","service":"inventory_counts","operation":"count","names":["medallion","part of a medallion","absent"]}]})");
        Request(CountRequest);
        TestFalse(TEXT("Inventory count requires data permission"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        P->Permissions.Add(TEXT("data"));
        FACEWorldObject Stack;
        const double InitialPackCount=H->PublicSnapshot(*P)->GetNumberField(TEXT("main_pack_item_count"));
        Stack.Guid=800001;Stack.ContainerId=Session.PlayerGuid;Stack.Name=TEXT("Part of a Medallion");Stack.StackSize=7;
        Session.WorldObjects.Add(Stack.Guid,Stack);
        FACEWorldObject Nearby=Stack;Nearby.Guid=800002;Nearby.ContainerId=0;
        Session.WorldObjects.Add(Nearby.Guid,Nearby);
        TestEqual(TEXT("A carried stack occupies one slot and a ground stack occupies none"),
            H->PublicSnapshot(*P)->GetNumberField(TEXT("main_pack_item_count")),InitialPackCount+1.);
        Request(CountRequest);
        const auto Reply=P->PluginEvents.Last()->AsObject();
        if(TestTrue(TEXT("Material count request succeeds"),Reply->GetBoolField(TEXT("ok"))))
        {
            const auto Counts=Reply->GetObjectField(TEXT("data"));
            TestEqual(TEXT("Only owned stack contributes to medallion count"),Counts->GetNumberField(TEXT("medallion")),7.);
            TestEqual(TEXT("Part also matches specific query"),Counts->GetNumberField(TEXT("part of a medallion")),7.);
            TestEqual(TEXT("Absent material returns zero"),Counts->GetNumberField(TEXT("absent")),0.);
        }
        Session.WorldObjects.Remove(Stack.Guid);Session.WorldObjects.Remove(Nearby.Guid);
    }
    {
        auto* Chat=NewObject<UACEUIGameplayBinder>(GI);Chat->Client=C;
        Chat->Canvas=NewObject<UACEUICanvasWidget>(GI);Chat->Canvas->WidgetTree=NewObject<UWidgetTree>(Chat->Canvas);
        Chat->ChatLog=NewObject<UScrollBox>(Chat->Canvas);Chat->MainChatTypeFilter=~uint64(0);Chat->GlobalChatTypeFilter=~uint64(0);
        C->OnRoutedChatMessage.AddDynamic(Chat,&UACEUIGameplayBinder::HandleChatMessage);
        const int32 Before=C->ChatHistory.Num();
        TestTrue(TEXT("Local plugin notice accepted"),Request(TEXT(R"({"requests":[{"id":"notice","service":"notice","operation":"show","text":"Plugin routing regression","palette_index":7}]})")));
        TestEqual(TEXT("Plugin notice reaches routed desktop/mobile/VR chat"),Chat->ChatLog->GetChildrenCount(),1);
        TestEqual(TEXT("Plugin notice is retained for chat rebind"),C->ChatHistory.Num(),Before+1);
        if(C->ChatHistory.Num()>Before)TestEqual(TEXT("Palette notice keeps the magic display type"),C->ChatHistory.Last().Type,ACEChatMessageType::Magic);
        if(C->ChatHistory.Num()>Before)TestEqual(TEXT("Plugin notice retains its routing category"),C->ChatHistory.Last().FilterType,ACEChatMessageType::Plugin);
        Chat->MainChatTypeFilter=0;
        Request(TEXT(R"({"requests":[{"id":"forced","service":"notice","operation":"show","text":"Explicit routing","window":0,"color":"red"}]})"));
        TestEqual(TEXT("Explicit notice routing bypasses the window category filter"),Chat->ChatLog->GetChildrenCount(),2);
        const auto SavedNotice=C->ChatHistory.Last();
        TestTrue(TEXT("Explicit notice route and color survive a HUD rebuild"),SavedNotice.ForcedWindows==1&&SavedNotice.Color.IsSet());
        {
            TGuardValue<uint8> Windows(C->CurrentChatWindows,SavedNotice.ForcedWindows);
            TGuardValue<TOptional<FLinearColor>> Color(C->CurrentChatColor,SavedNotice.Color);
            Chat->HandleChatMessage(SavedNotice.Text,SavedNotice.Sender,SavedNotice.Type,SavedNotice.FilterType);
            TestEqual(TEXT("History replay retains the explicit notice destination"),Chat->ChatLog->GetChildrenCount(),3);
        }
        C->OnRoutedChatMessage.RemoveDynamic(Chat,&UACEUIGameplayBinder::HandleChatMessage);
    }
    {
        FACEClientPlugin Observer;Observer.Id=TEXT("identify_observer");Observer.Companion=true;Observer.Api=2;
        Observer.Enabled=true;Observer.Running=true;Observer.Player=Session.PlayerGuid;Observer.Server=Session.ServerName;
        const auto Allegiance = ParseAPI(TEXT(R"({"action":"allegiance","operation":"swear","target":123456})"));
        FString AllegianceError;
        TestFalse(TEXT("Allegiance command requires its own permission"), H->CompanionAction(Observer, Allegiance, AllegianceError));
        TestTrue(TEXT("Missing allegiance permission is reported"), AllegianceError.Contains(TEXT("not permitted")));
        Observer.Permissions.Add(TEXT("allegiance"));
        TestFalse(TEXT("Allegiance action rejects a departed target"), H->CompanionAction(Observer, Allegiance, AllegianceError));
        TestEqual(TEXT("Departed player error identifies the targeting problem"), AllegianceError, FString(TEXT("Choose another nearby player")));
        Allegiance->SetNumberField(TEXT("target"), Session.PlayerGuid);
        TestFalse(TEXT("Companion cannot swear to its own character"), H->CompanionAction(Observer, Allegiance, AllegianceError));
        const auto Identify=ParseAPI(TEXT(R"({"action":"identify","target":12})"));
        TestFalse(TEXT("A read-only observer cannot request appraisal without permission"),H->CompanionAction(Observer,Identify,Error));
        Observer.Permissions.Add(TEXT("identify"));
        const int32 Selected=C->GetSelectedObject().Guid;
        TestTrue(TEXT("Companion can request targeted background appraisal"),H->CompanionAction(Observer,Identify,Error));
        TestEqual(TEXT("Targeted appraisal preserves the user's selection"),C->GetSelectedObject().Guid,Selected);
        TestTrue(TEXT("Targeted appraisal does not take automation ownership"),H->PolicyPlugin()==P);
        TestFalse(TEXT("Companion appraisal is rate limited"),H->CompanionAction(Observer,Identify,Error));
        Observer.NextCommand=0;
        TestFalse(TEXT("Companion cannot appraise an unknown object"),H->CompanionAction(Observer,ParseAPI(TEXT(R"({"action":"identify","target":123456})")),Error));
        {
            // GearCheck baselines appraise every worn piece; worn gear has no container and no world position.
            FACEWorldObject Worn;Worn.Guid=0x70000F01;Worn.Name=TEXT("Worn ring");Worn.WielderId=Session.PlayerGuid;Worn.CurrentWieldedLocation=0x40000;
            Session.WorldObjects.Add(Worn.Guid,Worn);Observer.NextCommand=0;
            {const bool WornOk=H->CompanionAction(Observer,ParseAPI(TEXT(R"({"action":"identify","target":1879052033})")),Error);
            TestTrue(FString::Printf(TEXT("Companion can appraise gear the character is wearing (%s)"),*Error),WornOk);}
            FACEWorldObject Other=Worn;Other.Guid=0x70000F02;Other.WielderId=Session.PlayerGuid+1;Other.ParentGuid=Session.PlayerGuid+1;
            Session.WorldObjects.Add(Other.Guid,Other);Observer.NextCommand=0;
            TestFalse(TEXT("Companion cannot appraise gear someone else is wearing"),H->CompanionAction(Observer,ParseAPI(TEXT(R"({"action":"identify","target":1879052034})")),Error));
            Session.WorldObjects.Remove(Worn.Guid);Session.WorldObjects.Remove(Other.Guid);Observer.NextCommand=0;
        }
        Request(TEXT(R"({"requests":[{"id":"sound-denied","service":"sound","operation":"play","asset":"alert.wav"}]})"));
        TestFalse(TEXT("Sound requires an explicit permission"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        P->Permissions.Add(TEXT("sound"));
        Request(TEXT(R"({"requests":[{"id":"sound-path","service":"sound","operation":"play","asset":"../alert.wav"}]})"));
        TestFalse(TEXT("Sound assets cannot escape their folder"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
        IFileManager::Get().MakeDirectory(*(Installed/TEXT("sounds")),true);
        TArray<uint8> Wave;auto LE=[&](uint32 V,int Bytes){for(int I=0;I<Bytes;++I)Wave.Add(uint8(V>>(I*8)));};
        auto Tag=[&](const char* T){for(int I=0;I<4;++I)Wave.Add(T[I]);};
        Tag("RIFF");LE(1636,4);Tag("WAVE");Tag("fmt ");LE(16,4);LE(1,2);LE(1,2);LE(8000,4);LE(16000,4);LE(2,2);LE(16,2);Tag("data");LE(1600,4);Wave.AddZeroed(1600);
        FFileHelper::SaveArrayToFile(Wave,*(Installed/TEXT("sounds/alert.wav")));
        Request(TEXT(R"({"requests":[{"id":"sound-valid","service":"sound","operation":"play","asset":"alert.wav"}]})"));
        TestTrue(TEXT("A bounded PCM16 sound is accepted"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    }
    TestTrue(TEXT("Save service accepted"),Request(TEXT(R"({"requests":[{"id":"save","service":"profiles","operation":"save","group":"Routes","name":"Loop","data":{"route":[{"cell":2103705613,"x":34,"y":104,"z":12}]}}]})")));
    TestTrue(TEXT("Profile write confirmed"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    Request(TEXT(R"({"requests":[{"id":"read","service":"profiles","operation":"read","group":"Routes","name":"Loop"}]})"));
    TestTrue(TEXT("Profile returns editable data"),P->PluginEvents.Last()->AsObject()->GetObjectField(TEXT("data"))->HasField(TEXT("route")));
    Request(TEXT(R"({"requests":[{"id":"bad","service":"profiles","operation":"save","group":"../ucm","name":"Default"}]})"));
    TestFalse(TEXT("Cannot escape plugin profile directory"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    Request(TEXT(R"({"requests":[{"id":"delete","service":"profiles","operation":"delete","group":"Routes","name":"Loop"}]})"));
    TestTrue(TEXT("Delete archives profile"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));
    TArray<FString> Archived;IFileManager::Get().FindFiles(Archived,*(Root/TEXT("Profiles/thirdparty/Deleted/Routes/*.json")),true,false);TestEqual(TEXT("Archived file preserved"),Archived.Num(),1);
    const FString Inbox=Root/TEXT("ImportInbox");IFileManager::Get().MakeDirectory(*Inbox,true);H->Settings->SetStringField(TEXT("ucm.folder"),Inbox);
    FFileHelper::SaveStringToFile(TEXT("uTank2 NAV 1.2\n2\n2\n0\n0\n0\n0.05\n0\n3\n0.01\n0\n0.05\n0\n1500\n"),*(Inbox/TEXT("Loop.nav")));
    Request(TEXT(R"({"requests":[{"id":"import","service":"import","operation":"convert","name":"Loop.nav"}]})"));
    const auto Imported=P->PluginEvents.Last()->AsObject();TestTrue(TEXT("Public import uses native VT adapter"),Imported->GetBoolField(TEXT("ok")));
    if(Imported->HasField(TEXT("data")))TestEqual(TEXT("Converted route retains both points"),Imported->GetObjectField(TEXT("data"))->GetArrayField(TEXT("route")).Num(),2);
    TestTrue(TEXT("Public import preserves original"),IFileManager::Get().FileExists(*(Inbox/TEXT("Loop.nav"))));
    Request(TEXT(R"({"requests":[{"id":"activate","service":"import","operation":"activate","name":"Loop.nav","profile_name":"ImportedLoop"}]})"));
    TestTrue(TEXT("Import activation saves own profile"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok"))&&P->ProfileName==TEXT("ImportedLoop"));
    TestEqual(TEXT("Activation applies native route"),P->Profile->GetArrayField(TEXT("route")).Num(),2);
    P->Profile->SetArrayField(TEXT("route"),{});
    Request(TEXT(R"({"requests":[{"id":"record","service":"route","operation":"record","kind":"walk"}]})"));
    TestTrue(TEXT("Native route point recorded in custom profile"),P->Profile->GetArrayField(TEXT("route")).Num()==1);
    Request(TEXT(R"({"requests":[{"id":"force","service":"force_buff","operation":"start"}]})"));TestTrue(TEXT("Custom force buff reaches snapshot"),H->PublicSnapshot(*P)->GetNumberField(TEXT("force_buff_request"))>0);
    Request(TEXT(R"({"requests":[{"id":"cancel","service":"force_buff","operation":"cancel"}]})"));
    H->Execute(*P,ParseAPI(TEXT(R"({"runtime_route":[{"cell":2103705613,"x":34,"y":104,"z":12},{"cell":2103705613,"x":40,"y":104,"z":12}],"route_point":2})")));
    TestEqual(TEXT("Custom plugin controls route point"),H->RoutePoint,2);H->DrawRoute();TestTrue(TEXT("Custom plugin route rendered with UCM geometry"),H->RouteMesh&&H->RouteMesh->GetNumSections()>0);
    H->CombatTarget=Rat.Guid;P->NextDecision=FPlatformTime::Seconds()+10;H->ObserveTargetHealth(Rat.Guid,0);TestTrue(TEXT("Target death wakes custom policy immediately"),P->NextDecision==0&&H->CombatTarget==0);
    H->ReportActivityFailure(*P,ParseAPI(TEXT(R"({"action":"loot","activity":"loot"})")),TEXT("Transfer rejected"));TestTrue(TEXT("Custom activity failure does not kill automation"),P->Running&&P->ActivityFailure.IsValid());
    auto FailureSnapshot=H->PublicSnapshot(*P);
    TestTrue(TEXT("Custom activity failure is observable"),FailureSnapshot->HasField(TEXT("activity_failure")));
    TestTrue(TEXT("Wire action error remains numeric for reused UCM policy"),FailureSnapshot->HasTypedField<EJson::Number>(TEXT("action_error")));
    TestTrue(TEXT("Native failures logged to custom plugin ring"),!P->LogEntries.IsEmpty());
    P->Permissions.Remove(TEXT("profiles"));TestFalse(TEXT("Profile patch permission enforced"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"profile_patch":{"combat":"off"}})")),Error));
    Request(TEXT(R"({"requests":[{"id":"deny","service":"profiles","operation":"save","name":"No"}]})"));TestFalse(TEXT("File service permission enforced"),P->PluginEvents.Last()->AsObject()->GetBoolField(TEXT("ok")));P->Permissions.Add(TEXT("profiles"));
    TestFalse(TEXT("Malformed route profile rejected before native use"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"profile_patch":{"route":[42]}})")),Error));
    TestFalse(TEXT("Malformed restock data rejected before native snapshot"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"profile_patch":{"restock":[42]}})")),Error));
    P->Permissions.Remove(TEXT("navigation"));TestFalse(TEXT("Route drawing permission enforced"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"runtime_route":[]})")),Error));P->Permissions.Add(TEXT("navigation"));
    auto Watcher=MakeShared<FACEClientPlugin>();Watcher->Id=TEXT("observer");Watcher->Companion=true;Watcher->Api=2;Watcher->Running=true;Watcher->Enabled=true;Watcher->Permissions={TEXT("ui"),TEXT("profiles")};H->Plugins.Add(Watcher);
    TestFalse(TEXT("Observer never becomes automation owner"),Watcher->IsPolicy());TestTrue(TEXT("Observer basic snapshot avoids inventory work"),!H->PublicSnapshot(*Watcher)->HasField(TEXT("inventory")));
    const auto PreviousRoute=H->RuntimeRoute;H->Stop(Watcher->Id);TestTrue(TEXT("Stopping observer preserves automation route"),H->RuntimeRoute==PreviousRoute&&P->Running);
    H->Stop(TEXT("ucm"));TestTrue(TEXT("Stopping inactive UCM preserves custom automation route"),H->RuntimeRoute==PreviousRoute&&P->Running);
    FACEPluginVM Library;TestTrue(TEXT("Reusable policy is the shipped implementation"),Library.Load(TEXT("return function(s,p) return builtinpolicy(s,p) end"),Error,TEXT("ucm")));
    auto Off=ParseAPI(TEXT(R"({"combat":"off","buffing":false,"recovery":false,"looting":false,"navigation":false,"meta_enabled":false})"));
    TestTrue(TEXT("Reused UCM policy executes on full native API snapshot"),Library.Step(H->PublicSnapshot(*P),Off,Output,Error));
    FACEPluginVM Workbench;const FString Example=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("Docs/Plugins/Examples/api_workbench");
    FString Source,Defaults;FFileHelper::LoadFileToString(Source,*(Example/TEXT("main.lua")));FFileHelper::LoadFileToString(Defaults,*(Example/TEXT("default.json")));
    TestTrue(TEXT("Documented author example loads"),Workbench.Load(Source,Error,TEXT("ucm")));P->PluginEvents.Reset();P->ResumeMetaPending=false;
    TestTrue(TEXT("Documented author example executes"),Workbench.Step(H->PublicSnapshot(*P),ParseAPI(*Defaults),Output,Error));
    if(Output){TestTrue(TEXT("Documented author UI/output accepted"),H->ApplyPublicOutput(*P,Output,Error));TestFalse(TEXT("Empty patch does not restart route/buff work"),P->ResumeMetaPending);}
    {
        FACEPluginVM ChatTools;const FString Folder=FPaths::GetPath(Example)/TEXT("chat_tools");
        FFileHelper::LoadFileToString(Source,*(Folder/TEXT("main.lua")));FFileHelper::LoadFileToString(Defaults,*(Folder/TEXT("default.json")));
        TestTrue(TEXT("Chat Tools example loads"),ChatTools.Load(Source,Error));
        auto ChatState=ParseAPI(TEXT(R"JSON({"time":10,"events":[],"chat_events":[{"color":0,"sender":"","raw_text":"quest - 1 solves (123)"}]})JSON"));
        if(!TestTrue(TEXT("Chat Tools example reads quest dump"),ChatTools.Step(ChatState,ParseAPI(*Defaults),Output,Error)))AddError(Error);
        if(Output){TestTrue(TEXT("Chat Tools example output validates"),H->ApplyPublicOutput(*P,Output,Error));TestEqual(TEXT("Example polling starts disabled"),Output->GetArrayField(TEXT("requests")).Num(),0);}
        ChatState=ParseAPI(TEXT(R"({"time":12,"events":[{"type":"click","id":"quests"}],"chat_events":[]})"));
        TestTrue(TEXT("Chat Tools example handles an on-demand command"),ChatTools.Step(ChatState,ParseAPI(*Defaults),Output,Error));
        if(Output)TestTrue(TEXT("Command response filtering precedes quest request"),Output->GetArrayField(TEXT("chat_filters")).Num()==1&&Output->GetArrayField(TEXT("requests")).Num()==1&&Output->GetArrayField(TEXT("requests"))[0]->AsObject()->GetStringField(TEXT("text"))==TEXT("/myquests"));
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"chat_filters":[]})")),Error);
    }
    FACEPluginVM Empty;TestTrue(TEXT("Empty collections script loads"),Empty.Load(TEXT("return function() return {profile_patch={route={},loot_rules={}},ui={{id='empty',type='select',options={}}},requests={}} end"),Error));
    TestTrue(TEXT("Empty Lua collections decode"),Empty.Step(Snapshot,Off,Output,Error));
    if(Output)TestTrue(TEXT("Empty route/rules/UI lists validate"),H->ApplyPublicOutput(*P,Output,Error));
    FACEPluginVM LongRoute;TestTrue(TEXT("Maximum route script loads"),LongRoute.Load(TEXT("return function() local r={} for i=1,2048 do r[i]={cell=2103705613,x=34,y=104,z=12,kind='walk'} end return {profile_patch={route=r}} end"),Error));
    TestTrue(TEXT("Structured output supports UCM's full route length"),LongRoute.Step(Snapshot,Off,Output,Error));
    if(Output)TestTrue(TEXT("Maximum route profile accepted"),H->ApplyPublicOutput(*P,Output,Error));
    if(FApp::CanEverRender())
    {
        H->ApplyPublicOutput(*P,UI,Error);FWidgetRenderer Renderer(false,true);auto Panel=H->MakePanel(P->Id);const FVector2D Size(740,880);auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
        for(int I=0;I<3;++I){Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TFunction<TSharedPtr<SWidget>(TSharedRef<SWidget>,FName)> FindVisible;
        FindVisible=[&](TSharedRef<SWidget> Widget,FName Tag)->TSharedPtr<SWidget>
        {
            if(!Widget->GetVisibility().IsVisible())return nullptr;
            if(Widget->GetTag()==Tag)return Widget;
            auto* Children=Widget->GetChildren();for(int32 I=0;I<Children->Num();++I)if(auto Found=FindVisible(Children->GetChildAt(I),Tag))return Found;
            return nullptr;
        };
        const auto StartButton=FindVisible(Panel,TEXT("PluginStartToggle"));
        H->ApplyPublicOutput(*P,Graphics,Error);
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        const auto GraphicFrame=FindVisible(Panel,TEXT("PluginControl.layers"));
        const auto GraphicImage=FindVisible(Panel,TEXT("PluginControl.art"));
        TestTrue(TEXT("Layered art renders at its requested fixed dimensions"),GraphicFrame&&GraphicFrame->GetCachedGeometry().GetLocalSize().Equals(FVector2D(220,100),1));
        TestTrue(TEXT("Custom image is present in the layered UI"),GraphicImage.IsValid());
        if(GraphicImage)
        {
            const auto Visual=GraphicImage->GetChildren()->GetChildAt(0);
            Visual->Tick(Visual->GetCachedGeometry(),0,0);
            TestEqual(TEXT("Native pulse starts at minimum opacity"),Visual->GetRenderOpacity(),.4f);
            Visual->Tick(Visual->GetCachedGeometry(),1,1);
            TestEqual(TEXT("Native pulse advances without another Lua callback"),Visual->GetRenderOpacity(),1.f);
        }
        TArray<FColor> GraphicPixels;Target->GameThread_GetRenderTargetResource()->ReadPixels(GraphicPixels);
        TArray64<uint8> GraphicPng;FImageUtils::PNGCompressImageArray(740,880,GraphicPixels,GraphicPng);
        FFileHelper::SaveArrayToFile(GraphicPng,*(FPaths::ProjectSavedDir()/TEXT("PublicAPI-graphics.png")));
        {
            const FString Gallery=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("Docs/Plugins/Examples/graphics_gallery");
            FString GallerySource;FACEPluginVM Demo;TSharedPtr<FJsonObject> DemoOutput;
            TestTrue(TEXT("Graphics Gallery example loads"),FFileHelper::LoadFileToString(GallerySource,*(Gallery/TEXT("main.lua")))&&Demo.Load(GallerySource,Error));
            TestTrue(TEXT("Graphics Gallery runs through the real Lua decoder"),Demo.Step(Snapshot,P->Profile,DemoOutput,Error));
            if(DemoOutput)
            {
                TGuardValue<FString> Directory(P->Directory,Gallery);
                P->Images=MakeShared<FACEPluginImageCache>();
                TestTrue(TEXT("Graphics Gallery uses the validated public API"),H->ApplyPublicOutput(*P,DemoOutput,Error));
                for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
                TestNotNull(TEXT("Bundled gallery PNG is loaded"),P->Images->Load(P->Directory,TEXT("sigil.png")));
                H->SetPluginWindowPinned(P->Id,true);
                ++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
                TestFalse(TEXT("Pinned gallery hides its Reset control immediately"),FindVisible(Panel,TEXT("PluginControl.restart")).IsValid());
                H->SetPluginWindowPinned(P->Id,false);
                ++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
                TestTrue(TEXT("Unpin restores Reset without Lua output"),FindVisible(Panel,TEXT("PluginControl.restart")).IsValid());
                Target->GameThread_GetRenderTargetResource()->ReadPixels(GraphicPixels);
                FImageUtils::PNGCompressImageArray(740,880,GraphicPixels,GraphicPng);
                FFileHelper::SaveArrayToFile(GraphicPng,*(FPaths::ProjectSavedDir()/TEXT("PublicAPI-gallery.png")));
            }
            P->Images=MakeShared<FACEPluginImageCache>();
        }
        H->ApplyPublicOutput(*P,UI,Error);
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TestTrue(TEXT("Default plugin controls retain separate Start and Stop"),StartButton&&FindVisible(Panel,TEXT("PluginStop")));
        TestTrue(TEXT("Default plugin retains settings and profiles"),FindVisible(Panel,TEXT("PluginSettings")).IsValid());
        TestTrue(TEXT("Runtime control options accepted"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"controls":"toggle","start_label":"Resume tracker","stop_label":"Pause tracker","settings":false}})")),Error));
        Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
        TestFalse(TEXT("Toggle removes the separate Stop button"),FindVisible(Panel,TEXT("PluginStop")).IsValid());
        TestFalse(TEXT("Settings opt-out hides the complete section"),FindVisible(Panel,TEXT("PluginSettings")).IsValid());
        TestTrue(TEXT("Presentation changes preserve existing controls"),StartButton==FindVisible(Panel,TEXT("PluginStartToggle")));
        if(StartButton)
        {
            auto Toggle=StaticCastSharedPtr<SButton>(StartButton);Toggle->SimulateClick();
            TestFalse(TEXT("Running toggle stops the plugin"),P->Running);Toggle->SimulateClick();
            TestTrue(TEXT("Stopped toggle starts the plugin"),P->Running);
            const auto Text=StaticCastSharedRef<STextBlock>(Toggle->GetChildren()->GetChildAt(0));
            TestEqual(TEXT("Toggle uses the running label"),Text->GetText().ToString(),FString(TEXT("Pause tracker")));
        }
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"controls":"none","settings":false,"status":false}})")),Error);
        ++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
        TestFalse(TEXT("HUD plugins can hide all native lifecycle buttons"),FindVisible(Panel,TEXT("PluginStartToggle")).IsValid()||FindVisible(Panel,TEXT("PluginStop")).IsValid());
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"ui":[{"id":"pagination_probe","type":"input","text":"Draft","value":"Retain this"}]})")),Error);
        ++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
        const auto RetainedInput=FindVisible(Panel,TEXT("PluginControl.pagination_probe"));
        TestTrue(TEXT("Default host still scrolls"),FindVisible(Panel,TEXT("PluginScroll")).IsValid());
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"controls":"none","settings":false,"status":false,"scroll":false}})")),Error);
        for(int I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TestFalse(TEXT("Paginated host removes scroll box"),FindVisible(Panel,TEXT("PluginScroll")).IsValid());
        TestTrue(TEXT("Changing scroll policy retains live controls"),RetainedInput&&FindVisible(Panel,TEXT("PluginControl.pagination_probe"))==RetainedInput);
        TestTrue(TEXT("Available panel size reaches Lua snapshots"),H->PublicSnapshot(*P)->HasTypedField<EJson::Object>(TEXT("panel"))&&P->PanelSize.Y>0&&P->PanelSize.Y<=Size.Y);
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{}})")),Error);
        ++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
        TestTrue(TEXT("Empty presentation restores default controls and settings"),FindVisible(Panel,TEXT("PluginStop"))&&FindVisible(Panel,TEXT("PluginSettings")));
        TestTrue(TEXT("Default scrolling restored without replacing controls"),FindVisible(Panel,TEXT("PluginScroll"))&&FindVisible(Panel,TEXT("PluginControl.pagination_probe"))==RetainedInput);
        H->ApplyPublicOutput(*P,UI,Error);
        {
            auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();TestTrue(TEXT("Inventory icon test loads DAT artwork"),Dat->LoadDatDirectory(ACETestDatDirectory()));
            FACESupplyEntry Item;Item.Icon=0x06004CF7;Item.ItemType=ACEItemType::Container;Item.Overlay=0x06006C37;Item.Underlay=0x060010F9;Item.Effects=1;
            auto Row=MakeShared<FJsonObject>();Row->SetStringField(TEXT("id"),TEXT("inventory_icon"));Row->SetStringField(TEXT("type"),TEXT("item_icon"));
            Row->SetNumberField(TEXT("icon"),uint32(Item.Icon));Row->SetNumberField(TEXT("item_type"),uint32(Item.ItemType));Row->SetNumberField(TEXT("overlay"),uint32(Item.Overlay));Row->SetNumberField(TEXT("effects"),Item.Effects);
            Row->SetNumberField(TEXT("underlay"),uint32(Item.Underlay));
            auto IconOutput=MakeShared<FJsonObject>();IconOutput->SetArrayField(TEXT("ui"),{MakeShared<FJsonValueObject>(Row)});
            TestTrue(TEXT("Inventory artwork control applies"),H->ApplyPublicOutput(*P,IconOutput,Error));
            auto Icons=H->MakeCompanionPanel(P->Id);TSharedPtr<SWidget> Layers;
            TFunction<void(TSharedRef<SWidget>)> FindLayers=[&](TSharedRef<SWidget> Widget){if(Widget->GetType()==TEXT("SOverlay"))Layers=Widget;auto* Ch=Widget->GetChildren();for(int32 I=0;I<Ch->Num();++I)FindLayers(Ch->GetChildAt(I));};FindLayers(Icons);
            if(TestTrue(TEXT("Item icon contains both retail layers"),Layers&&Layers->GetChildren()->Num()==2))
            {
                const auto Theme=FACEPluginStyle::Use(H,P->Id);
                auto Reference=SNew(SOverlay)+SOverlay::Slot()[SNew(SImage).Image(Theme->ItemImage(Item,false))]+SOverlay::Slot()[SNew(SImage).Image(Theme->ItemImage(Item,true))];
                auto* IconTarget=FWidgetRenderer::CreateTargetFor(FVector2D(32,32),TF_Bilinear,true);
                TArray<FColor> Expected,Actual;FReadSurfaceDataFlags Flags;Flags.SetLinearToGamma(false);
                Renderer.DrawWidget(IconTarget,Reference,FVector2D(32,32),0);FlushRenderingCommands();IconTarget->GameThread_GetRenderTargetResource()->ReadPixels(Expected,Flags);
                Renderer.DrawWidget(IconTarget,Layers.ToSharedRef(),FVector2D(32,32),0);FlushRenderingCommands();IconTarget->GameThread_GetRenderTargetResource()->ReadPixels(Actual,Flags);
                TestTrue(TEXT("Lua item artwork matches Supply Ledger pixels including effects and overlay"),Actual.Num()==1024&&Actual==Expected);
                TestTrue(TEXT("Rendered icon contains visible artwork"),Actual.ContainsByPredicate([](const FColor& C){return C.R>32||C.G>32||C.B>32;}));
                TArray64<uint8> Png;FImageUtils::PNGCompressImageArray(32,32,Actual,Png);FFileHelper::SaveArrayToFile(Png,*(FPaths::ProjectSavedDir()/TEXT("PublicAPI-item-icon.png")));IconTarget->ReleaseResource();
            }
            H->ApplyPublicOutput(*P,UI,Error);
        }
        TestTrue(TEXT("Title can change with the window already open"),H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"title":"Live quest progress"}})")),Error));
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        int32 TitleCount=0;TFunction<void(TSharedRef<SWidget>)> CountTitles=[&](TSharedRef<SWidget> Widget)
        {
            if(!Widget->GetVisibility().IsVisible())return;
            if(Widget->GetType()==TEXT("SACEPluginText")&&StaticCastSharedRef<STextBlock>(Widget)->GetText().ToString()==TEXT("Live quest progress"))++TitleCount;
            auto* Children=Widget->GetChildren();for(int32 I=0;I<Children->Num();++I)CountTitles(Children->GetChildAt(I));
        };CountTitles(Panel);TestEqual(TEXT("Standalone plugin content does not duplicate its window title"),TitleCount,0);
        H->SetWaypointOption(TEXT("arrow"),false);H->SetWaypointOption(TEXT("dungeon_overlay"),false);
        H->SavePluginWindowPosition(P->Id,FVector2D(50,10));H->SavePluginWindowPosition(P->Id+TEXT(".size"),FVector2D(680,860));
        auto Desktop=SNew(SACEPluginDesktop).Host(H);Desktop->Toggle(P->Id);
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Desktop,Size,0);FlushRenderingCommands();}
        TitleCount=0;CountTitles(Desktop);TestEqual(TEXT("Plugin window shows its title exactly once in the frame"),TitleCount,1);
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"title":"Updated tracker title"}})")),Error);
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Desktop,Size,0);FlushRenderingCommands();}
        TitleCount=0;CountTitles(Desktop);TestEqual(TEXT("Open frame no longer displays the old title"),TitleCount,0);
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"title":"Live quest progress"}})")),Error);
        for(int32 I=0;I<3;++I){++GFrameCounter;Renderer.DrawWidget(Target,Desktop,Size,0);FlushRenderingCommands();}
        TitleCount=0;CountTitles(Desktop);TestEqual(TEXT("Title bar updates live without adding a content heading"),TitleCount,1);
        TArray<FColor> DesktopPixels;Target->GameThread_GetRenderTargetResource()->ReadPixels(DesktopPixels);
        TArray64<uint8> DesktopPng;FImageUtils::PNGCompressImageArray(740,880,DesktopPixels,DesktopPng);
        FFileHelper::SaveArrayToFile(DesktopPng,*(FPaths::ProjectSavedDir()/TEXT("PublicAPI-window.png")));
        auto Badge=SNew(SACEPluginBadge).Plugin(P);Renderer.DrawWidget(Target,Badge,FVector2D(26,26),0);FlushRenderingCommands();
        TestEqual(TEXT("Custom plugin icon uses aspect-preserving scale widget"),Badge->GetChildren()->GetChildAt(0)->GetChildren()->GetChildAt(0)->GetType(),FName(TEXT("SScaleBox")));
        H->ApplyPublicOutput(*P,ParseAPI(TEXT(R"({"presentation":{"icon":"missing.png"}})")),Error);
        ++GFrameCounter;Renderer.DrawWidget(Target,Badge,FVector2D(26,26),0);FlushRenderingCommands();
        TestEqual(TEXT("Unavailable image displays native plugin emblem"),Badge->GetChildren()->GetChildAt(0)->GetChildren()->GetChildAt(0)->GetType(),FName(TEXT("SACEPluginIcon")));
        Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();
        TArray<FColor> Pixels;FReadSurfaceDataFlags Flags;Flags.SetLinearToGamma(false);Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels,Flags);
        TArray64<uint8> Png;FImageUtils::PNGCompressImageArray(740,880,Pixels,Png);FFileHelper::SaveArrayToFile(Png,*(FPaths::ProjectSavedDir()/TEXT("PublicAPI-panel.png")));Target->ReleaseResource();
    }
    H->Stop(P->Id);TestFalse(TEXT("Public automation stops normally"),P->Running);
    P->Profile=Off;P->Profile->SetBoolField(TEXT("mana_charges_when_off"),true);H->NextIdleManaDecision=0;H->Tick(0);
    TestTrue(TEXT("Custom plugin can opt into stopped gear recharge"),H->IdleManaOwner==P->Id&&H->IdleManaVM.IsValid()&&!H->IdleManaFailed&&!P->Running);
    const auto ModSources=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods");
    FString Packages;
    TArray<ACEPluginCatalog::FEntry> Releases;
    if(FParse::Value(FCommandLine::Get(),TEXT("OfficialPluginFixtureDir="),Packages))
    {
        FString Xml;
        if(!TestTrue(TEXT("Read official package descriptors"),FFileHelper::LoadFileToString(Xml,*(ModSources/TEXT("legacy-plugins.xml")))&&ACEPluginCatalog::Parse(Xml,Releases,Error)))return false;
    }
    else if(!IFileManager::Get().FileExists(*(ModSources/TEXT("ucm/plugin.json"))))
    {
        AddInfo(TEXT("Supply -OfficialPluginFixtureDir to run the standalone official plugin cases in a packaged client."));
        return true;
    }
    for(const FString Id:{TEXT("ucm"),TEXT("itemtools"),TEXT("foundry"),TEXT("derethlens"),TEXT("thirdeye"),TEXT("ucmmicro")})
    {
        H->StorageRoot=Root/TEXT("Standalone")/Id;
        H->Settings=MakeShared<FJsonObject>();H->Discover();
        if(!Packages.IsEmpty())
        {
            TGuardValue<EACESessionState> AtAccountScreen(Session.State,EACESessionState::Disconnected);
            const auto* Release=Releases.FindByPredicate([&Id](const auto& Entry){return Entry.Id==Id;});
            TArray<uint8> Bytes;
            if(!TestTrue(Id+TEXT(" official package found"),Release&&FFileHelper::LoadFileToArray(Bytes,*(Packages/(Id+TEXT(".acplugin"))))))return false;
            if(!ACEPluginCatalog::Install(*H,*Release,Bytes,Error)){AddError(Id+TEXT(": ")+Error);return false;}
        }
        else
        {
            const FString Destination=H->StorageRoot/TEXT("Installed")/Id;
            auto& Files=FPlatformFileManager::Get().GetPlatformFile();
            Files.CreateDirectoryTree(*Destination);
            if(!TestTrue(Id+TEXT(" standalone files copied"),Files.CopyDirectoryTree(*Destination,*(ModSources/Id),true)))return false;
            H->Discover();
        }
        const auto Only=H->Find(Id);
        if(!TestTrue(Id+TEXT(" is the sole installed plugin"),Only&&H->Plugins.Num()==1))return false;
        H->SetEnabled(Id,true);
        if(!TestTrue(Id+TEXT(" starts in-world"),H->Start(Id))){AddError(H->Notice+TEXT(" ")+Only->Status);return false;}
        Only->NextDecision=0;Only->NextAction=0;H->Tick(0);
        TestTrue(Id+TEXT(" completed its first gameplay decision: ")+Only->Status,
            Only->CompanionError.IsEmpty()&&!Only->Status.Contains(TEXT("error"),ESearchCase::IgnoreCase)&&
            (Only->Running||(Id==TEXT("itemtools")&&!Only->Status.IsEmpty())));
        if(Id==TEXT("ucmmicro"))
        {
            TestTrue(TEXT("Micro's force buff targets its own active driver"),H->RequestForceBuff(Id)&&H->IsForceBuffRequested());
            H->CancelForceBuff(Id);TestTrue(TEXT("Micro can cancel its own buff without stopping its driver"),Only->Running&&!H->IsForceBuffRequested());
        }
        H->Stop(Id);
    }
    return true;
}
#endif
