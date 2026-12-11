#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "ACEClientChatCommands.h"
#include "Interfaces/IPluginManager.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginVM.h"
#include "Mods/ACEPluginTradeAcceptance.h"
#include "Mods/ACEPluginCharacterEvents.h"
#include "Mods/ACEVTProfile.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Slate/WidgetRenderer.h"
#include "ImageUtils.h"
#include "RenderingThread.h"
#include "ProceduralMeshComponent.h"
#include "Widgets/Input/SButton.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/FileManager.h"
#include "ACERuntimeOptions.h"
#include "ACEDatSubsystem.h"
#include "ACETestDatDirectory.h"
#include "Mods/ACEPluginStyle.h"

namespace
{
    TSharedPtr<FJsonObject> J(const TCHAR* Text)
    {TSharedPtr<FJsonObject> O;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O);return O;}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginCompanionTest,"ACE.Plugins.Companions",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginCompanionTest::RunTest(const FString&)
{
    auto Empty=MakeShared<FJsonObject>();TSharedPtr<FJsonObject> Output;FString Error;
    for(const TCHAR* Source:{TEXT("return function() local t={};t.x=t;return {state=t} end"),
        TEXT("return function() return {state={x=0/0}} end"),TEXT("return function() return {state={x=function() end}} end"),
        TEXT("return function() return {ui={[1]={id='a'},[3]={id='b'}}} end"),TEXT("return function() local t={};for i=1,1025 do t[i]=i end;return {ui=t} end")})
    {FACEPluginVM VM;TestTrue(TEXT("Invalid-output fixture loads"),VM.Load(Source,Error));TestFalse(TEXT("Invalid structured output is bounded and rejected"),VM.Step(Empty,Empty,Output,Error));}
    FACEPluginVM VM;TestTrue(TEXT("Structured fixture loads"),VM.Load(TEXT("return function(s) return {state={quest={count=12,goal=50}},ui={{id='target',text='Red Rat',action='select',target=12}},markers={},messages={}} end"),Error));
    TestTrue(TEXT("Structured output works"),VM.Step(Empty,Empty,Output,Error));
    TestEqual(TEXT("Nested state preserved"),Output->GetObjectField(TEXT("state"))->GetObjectField(TEXT("quest"))->GetNumberField(TEXT("count")),12.);
    TestTrue(TEXT("Empty Lua table normalized as marker array"),Output->GetArrayField(TEXT("markers")).IsEmpty());

    const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).RequiresHitProxies(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false);
    auto* W=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
    auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);auto* GI=NewObject<UGameInstance>(GEngine);W->SetGameInstance(GI);
    Context.OwningGameInstance=GI;Context.SetCurrentWorld(W);GI->OnWorldChanged(nullptr,W);GI->Init();
    auto* H=GI->GetSubsystem<UACEPluginSubsystem>();auto* C=GI->GetSubsystem<UACEClientSubsystem>();
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/Companions")/FGuid::NewGuid().ToString(EGuidFormats::Digits);
    H->StorageRoot=Root;H->Settings=MakeShared<FJsonObject>();
    ON_SCOPE_EXIT {GI->Shutdown();GEngine->DestroyWorldContext(W);W->DestroyWorld(false);IFileManager::Get().DeleteDirectory(*Root,false,true);};
    const FString Installed=Root/TEXT("Installed/test_tracker");IFileManager::Get().MakeDirectory(*Installed,true);
    FFileHelper::SaveStringToFile(TEXT(R"({"api":1,"mode":"companion","id":"test_tracker","name":"Test Tracker","permissions":["chat","state","ui","markers","waypoint","messaging","commands"]})"),*(Installed/TEXT("plugin.json")));
    FFileHelper::SaveStringToFile(TEXT("{}"),*(Installed/TEXT("default.json")));
    FFileHelper::SaveStringToFile(TEXT("return function(s) return {status='active'} end"),*(Installed/TEXT("main.lua")));
    const TCHAR* ManifestOptions[]={TEXT(R"({"update_interval":2,"snapshot_fields":["char_ints","health"]})"),
        TEXT(R"({"update_interval":0.1})"),TEXT(R"({"update_interval":61})"),TEXT(R"({"update_interval":"2"})"),
        TEXT(R"({"snapshot_fields":[7]})"),TEXT(R"({"snapshot_fields":"health"})"),
        TEXT(R"({"chat_history":false,"chat_subscriptions":[{"id":"kills","prefix":"You have killed"}]})"),
        TEXT(R"({"chat_history":"false"})"),TEXT(R"({"chat_subscriptions":[{"id":"bad","pattern":"["}]})"),
        TEXT(R"({"provides":["quest_tracker"]})"),TEXT(R"({"provides":["global_variables"]})"),TEXT(R"({"provides":["anything"]})"),TEXT(R"({"chat_alias":"ub"})")};
    for(int32 I=0;I<UE_ARRAY_COUNT(ManifestOptions);++I)
    {
        auto M=J(ManifestOptions[I]);const FString Id=FString::Printf(TEXT("snapshot_fixture_%d"),I);
        M->SetStringField(TEXT("id"),Id);M->SetStringField(TEXT("name"),Id);M->SetNumberField(TEXT("api"),2);M->SetStringField(TEXT("mode"),TEXT("companion"));
        M->SetArrayField(TEXT("permissions"),{MakeShared<FJsonValueString>(TEXT("data")),MakeShared<FJsonValueString>(TEXT("chat")),MakeShared<FJsonValueString>(TEXT("identify")),MakeShared<FJsonValueString>(TEXT("sound"))});
        const FString Dir=Root/TEXT("Installed")/Id;IFileManager::Get().MakeDirectory(*Dir,true);
        FString Text;FJsonSerializer::Serialize(M.ToSharedRef(),TJsonWriterFactory<>::Create(&Text));
        FFileHelper::SaveStringToFile(Text,*(Dir/TEXT("plugin.json")));
        FFileHelper::SaveStringToFile(TEXT("{}"),*(Dir/TEXT("default.json")));
        FFileHelper::SaveStringToFile(TEXT("return function() end"),*(Dir/TEXT("main.lua")));
    }
    H->Discover();auto P=H->Find(TEXT("test_tracker"));if(!TestTrue(TEXT("Companion manifest discovered"),P&&P->Companion))return false;
    for(int32 I=0;I<UE_ARRAY_COUNT(ManifestOptions);++I)
        TestEqual(FString::Printf(TEXT("Manifest observation fixture %d accepts only valid options"),I),H->Find(FString::Printf(TEXT("snapshot_fixture_%d"),I)).IsValid(),I==0||I==6||I==9);
    {auto Provider=H->FindProvider(TEXT("quest_tracker"));H->Find(TEXT("snapshot_fixture_9"))->Enabled=true;Provider=H->FindProvider(TEXT("quest_tracker"));
    TestTrue(TEXT("A plugin declaring a role provides it; roles need their matching permission"),Provider&&Provider->Id==TEXT("snapshot_fixture_9")&&!H->FindProvider(TEXT("global_variables")));}
    if(auto Selected=H->Find(TEXT("snapshot_fixture_6")))
        TestTrue(TEXT("Manifest subscription and fresh-start option are applied"),Selected->SelectiveChat&&!Selected->ChatHistory&&Selected->ChatSubscriptions.Num()==1);
    if(auto Selected=H->Find(TEXT("snapshot_fixture_0")))
        TestTrue(TEXT("Manifest choices reach the scheduler and snapshot filter"),Selected->UpdateInterval==2&&Selected->SelectiveSnapshot&&Selected->WantsSnapshotField(TEXT("health"))&&!Selected->WantsSnapshotField(TEXT("inventory")));
    C->Session=MakeShared<FACESession>();auto& Session=*C->Session;Session.State=EACESessionState::InWorld;Session.PlayerGuid=0x50000001;Session.ServerName=TEXT("Companion Test");
    Session.PlayerPosition.CellId=0x7D64000D;Session.PlayerPosition.Location=FVector(34,104,12);
    Session.PlayerVitals.bValid=true;Session.PlayerVitals.Health=100;Session.PlayerVitals.MaxHealth=100;
    FACEWorldObject Player;Player.Guid=Session.PlayerGuid;Player.Name=TEXT("Test character");Player.Position=Session.PlayerPosition;Player.bIsPlayer=true;Session.WorldObjects.Add(Player.Guid,Player);
    FACEWorldObject Rat;Rat.Guid=12;Rat.Name=TEXT("Red Rat");Rat.ItemType=ACEItemType::Creature;Rat.bHasPosition=true;Rat.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;Rat.Position=Session.PlayerPosition;Rat.Position.Location.X+=5;Session.WorldObjects.Add(Rat.Guid,Rat);
    H->SetEnabled(P->Id,true);
    {
        using namespace ACEPluginCharacterEvents;
        auto Receiver=MakeShared<FACEClientPlugin>();Receiver->Api=2;Receiver->Enabled=true;Receiver->Companion=true;
        Receiver->Permissions.Add(TEXT("data"));H->Plugins.Add(Receiver);
        ON_SCOPE_EXIT {H->Plugins.Remove(Receiver);};
        Receiver->SnapshotFields.Add(TEXT("character_events"));
        Emit(Session,EPhase::Enter,Player.Name,Player.Guid);
        Emit(Session,EPhase::InWorld);
        Emit(Session,EPhase::Description);
        Emit(Session,EPhase::Description);
        if(!TestEqual(TEXT("Actual login stages delivered once before companion start"),Receiver->PluginEvents.Num(),2))return false;
        TestEqual(TEXT("Retail login order preserved"),Receiver->PluginEvents[0]->AsObject()->GetStringField(TEXT("event")),FString(TEXT("Login")));
        TestEqual(TEXT("Login includes actual character"),Receiver->PluginEvents[1]->AsObject()->GetStringField(TEXT("name")),Player.Name);
        Receiver->PluginEvents.Reset();
        Receiver->Running=true;Receiver->VMSession=C->Session;Receiver->Player=Player.Guid;
        ObserveSystemLine(Session,TEXT("You've lost a coin!"));
        TestTrue(TEXT("Item message without own death does not fire"),Receiver->PluginEvents.IsEmpty());
        Emit(Session,EPhase::Victim,TEXT("You were slain!"));
        ObserveSystemLine(Session,TEXT("You've lost a coin!"));
        ObserveSystemLine(Session,TEXT("You've lost a coin!"));
        Emit(Session,EPhase::Logoff);
        if(!TestEqual(TEXT("One paired death and one logout"),Receiver->PluginEvents.Num(),2))return false;
        TestEqual(TEXT("Player death carries lost items"),Receiver->PluginEvents[0]->AsObject()->GetStringField(TEXT("droppeditems")),FString(TEXT("a coin!")));
        TestEqual(TEXT("Player death carries victim text"),Receiver->PluginEvents[0]->AsObject()->GetStringField(TEXT("deathmessage")),FString(TEXT("You were slain!")));
        TestEqual(TEXT("Logout is a distinct event"),Receiver->PluginEvents[1]->AsObject()->GetStringField(TEXT("event")),FString(TEXT("Logout")));
    }
    {
        FACEClientPlugin Caster;
        Caster.Companion=true;Caster.Enabled=true;Caster.Running=true;Caster.Player=Player.Guid;Caster.Server=Session.ServerName;
        Caster.Id=TEXT("cast_fixture");
        auto Intent=MakeShared<FJsonObject>();
        Intent->SetStringField(TEXT("action"),TEXT("cast_spell"));
        Intent->SetNumberField(TEXT("spell"),777777);
        Intent->SetNumberField(TEXT("target"),uint32(Player.Guid));
        Intent->SetBoolField(TEXT("on_target"),false);
        FString CastError;
        TestFalse(TEXT("Companion casts require explicit cast permission"),H->CompanionAction(Caster,Intent,CastError));
        TestTrue(TEXT("Permission error identifies the rejected action"),CastError.Contains(TEXT("not permitted")));
        Caster.Permissions.Add(TEXT("cast"));
        TestFalse(TEXT("An impossible spell cannot start via companion action"),H->CompanionAction(Caster,Intent,CastError));
        TestTrue(TEXT("No pending cast created by denied requests"),H->PendingSpell==0);
    }
    {
        FACEClientPlugin EquipmentReader;
        EquipmentReader.Companion=true;EquipmentReader.Enabled=true;EquipmentReader.Running=true;
        EquipmentReader.Player=Player.Guid;EquipmentReader.Server=Session.ServerName;EquipmentReader.VMSession=C->GetSession();
        EquipmentReader.Permissions.Add(TEXT("commands"));
        auto Change=J(TEXT(R"({"action":"profile_unequip","item":60412,"wcid":1234})"));
        FString EquipError;
        TestFalse(TEXT("Equipment profile requires inventory permission"),H->CompanionAction(EquipmentReader,Change,EquipError));
        EquipmentReader.Permissions.Add(TEXT("inventory"));
        FACEWorldObject Robe;Robe.Guid=60412;Robe.Name=TEXT("Fixture Robe");Robe.ItemType=ACEItemType::Clothing;
        Robe.WeenieClassId=1234;Robe.ValidLocations=4;Robe.CurrentWieldedLocation=4;Robe.WielderId=43;
        Session.WorldObjects.Add(Robe.Guid,Robe);
        TestFalse(TEXT("Other character equipment cannot be stowed"),H->CompanionAction(EquipmentReader,Change,EquipError));
        Session.WorldObjects[Robe.Guid].WielderId=Player.Guid;
        Change->SetNumberField(TEXT("wcid"),1235);
        TestFalse(TEXT("Stale equipment template rejected"),H->CompanionAction(EquipmentReader,Change,EquipError));
        Change->SetNumberField(TEXT("wcid"),1234);
        TGuardValue<decltype(Session.PendingInventoryTransfers)> RestoreTransfers(Session.PendingInventoryTransfers,Session.PendingInventoryTransfers);
        TGuardValue<decltype(Session.RetailInventoryActivity)> RestoreActivity(Session.RetailInventoryActivity,Session.RetailInventoryActivity);
        TGuardValue<int32> RestoreCapacity(Session.WorldObjects[Player.Guid].ItemsCapacity,30);
        TestTrue(TEXT("Confirmed-owned equipped item can be stowed"),H->CompanionAction(EquipmentReader,Change,EquipError));
        TestTrue(TEXT("Stow waits on authoritative transfer"),Session.PendingInventoryTransfers.Contains(Robe.Guid));
        TestTrue(TEXT("Sending does not mark item unequipped"),Session.WorldObjects[Robe.Guid].CurrentWieldedLocation!=0);
        Session.WorldObjects.Remove(Robe.Guid);
    }
    {
        FACEClientPlugin MerchantReader;
        MerchantReader.Id=TEXT("vendor_fixture");
        MerchantReader.Companion=true;
        MerchantReader.Permissions={TEXT("profiles"),TEXT("data"),TEXT("inventory")};
        TGuardValue<int32> RestoreMerchant(Session.OpenVendorGuid,72);
        TGuardValue<decltype(Session.VendorMerchandise)> RestoreStock(Session.VendorMerchandise,{});
        const FString Library=H->UserDirectory()/TEXT("Profiles")/MerchantReader.Id/TEXT("Library/r_vendor");
        const FString CharacterFolder=Library/TEXT("worlds")/Session.ServerName/TEXT("characters")/Player.Name;
        const FString SharedFolder=Library/TEXT("shared");
        IFileManager::Get().MakeDirectory(*CharacterFolder,true);
        IFileManager::Get().MakeDirectory(*SharedFolder,true);
        const TCHAR* ValueRule=TEXT("UTL\r\n1\r\n1\r\nRing value\r\n\r\n0;1;12\r\n7\r\n6\r\n19\r\n");
        if(!TestTrue(TEXT("Write character merchant profile"),FFileHelper::SaveStringToFile(ValueRule,*(CharacterFolder/TEXT("Smith.utl")))))return false;
        if(!TestTrue(TEXT("Write shared merchant fallback"),FFileHelper::SaveStringToFile(ValueRule,*(SharedFolder/TEXT("default.utl")))))return false;
        auto Request=[&](const TCHAR* Op,int Vendor,int Offset,const TCHAR* Name,TSharedPtr<FJsonObject> Document=nullptr)
        {
            MerchantReader.NextService=0;
            MerchantReader.PluginEvents.Reset();
            auto In=J(TEXT(R"({"requests":[{"id":"fixture","service":"import"}]})"));
            auto R=In->GetArrayField(TEXT("requests"))[0]->AsObject();
            R->SetStringField(TEXT("operation"),Op);R->SetStringField(TEXT("name"),Name);
            if(Document)R->SetObjectField(TEXT("data"),Document);
            R->SetNumberField(TEXT("vendor"),Vendor);R->SetNumberField(TEXT("offset"),Offset);
            H->ApplyPluginServices(MerchantReader,In,Error);
            if(MerchantReader.PluginEvents.Num()==1)return MerchantReader.PluginEvents[0]->AsObject();
            AddError(TEXT("Merchant service must return one result"));
            return J(TEXT(R"({"ok":false})"));
        };
        {
            const FString EquipRoot=H->UserDirectory()/TEXT("Profiles")/MerchantReader.Id/TEXT("Library/r_equip");
            const FString World=EquipRoot/TEXT("worlds")/Session.ServerName;
            const FString Personal=World/TEXT("characters")/Player.Name;
            IFileManager::Get().MakeDirectory(*Personal,true);
            IFileManager::Get().MakeDirectory(*(World/TEXT("shared")),true);
            if(!TestTrue(TEXT("Write personal equipment default"),FFileHelper::SaveStringToFile(ValueRule,*(Personal/TEXT("default.utl")))))return false;
            if(!TestTrue(TEXT("Write server equipment profile"),FFileHelper::SaveStringToFile(ValueRule,*(World/TEXT("shared/Gear.utl")))))return false;
            const auto Exact=Request(TEXT("equipment_profile"),0,0,TEXT("Gear.utl"));
            if(!TestTrue(TEXT("Equipment lookup returns server match"),Exact->GetBoolField(TEXT("ok"))))return false;
            TestEqual(TEXT("Exact server profile precedes character default"),Exact->GetStringField(TEXT("file")),FString(TEXT("Gear.utl")));
            const auto Default=Request(TEXT("equipment_profile"),0,0,TEXT("Missing.utl"));
            if(!TestTrue(TEXT("Missing equipment profile resolves personal default"),Default->GetBoolField(TEXT("ok"))))return false;
            TestEqual(TEXT("Equipment fallback reports actual name"),Default->GetStringField(TEXT("file")),FString(TEXT("default.utl")));
            const FString ImportedGear=Personal/TEXT("Gear.utl");
            if(!TestTrue(TEXT("Seed same-name imported personal profile"),FFileHelper::SaveStringToFile(ValueRule,*ImportedGear)))return false;
            const auto Created=J(TEXT(R"({"format":"utl","rules":[{"label":"Saved gear","priority":0,"action_id":1,"requirements":[{"type":12,"body":"6\r\n19\r\n"}]}]})"));
            if(!TestTrue(TEXT("Create personal equipment profile"),Request(TEXT("equipment_create"),0,0,TEXT("Gear.utl"),Created)->GetBoolField(TEXT("ok"))))return false;
            const auto Listing=Request(TEXT("equipment_list"),0,0,TEXT("Gear*.utl"));
            if(!TestTrue(TEXT("List created profile"),Listing->GetBoolField(TEXT("ok"))))return false;
            const auto& Listed=Listing->GetArrayField(TEXT("files"));
            if(!TestEqual(TEXT("Both same-name profiles are listed"),Listed.Num(),2))return false;
            TestEqual(TEXT("Personal profile first"),Listed[0]->AsObject()->GetStringField(TEXT("scope")),FString(TEXT("character")));
            TestEqual(TEXT("Server profile second"),Listed[1]->AsObject()->GetStringField(TEXT("scope")),FString(TEXT("server")));
            FString ImportedAfterCreate;
            if(!TestTrue(TEXT("Imported equipment file is still readable"),FFileHelper::LoadFileToString(ImportedAfterCreate,*ImportedGear)))return false;
            TestEqual(TEXT("Saving local equipment preserves imported rule text"),ImportedAfterCreate,FString(ValueRule));
            TestFalse(TEXT("Invalid replacement is rejected"),Request(TEXT("equipment_create"),0,0,TEXT("Gear.utl"),J(TEXT("{}")))->GetBoolField(TEXT("ok")));
            const auto Reload=Request(TEXT("equipment_profile"),0,0,TEXT("Gear.utl"));
            if(!TestTrue(TEXT("Reopen equipment profile after rejected update"),Reload->GetBoolField(TEXT("ok"))))return false;
            const auto& Reloaded=Reload->GetObjectField(TEXT("data"))->GetArrayField(TEXT("loot_rules"));
            if(!TestEqual(TEXT("One saved equipment rule"),Reloaded.Num(),1))return false;
            TestEqual(TEXT("Reopened character profile keeps the requested rule"),Reloaded[0]->AsObject()->GetStringField(TEXT("label")),FString(TEXT("Saved gear")));
            TestFalse(TEXT("Equipment lookup rejects relative paths"),Request(TEXT("equipment_profile"),0,0,TEXT("../Gear.utl"))->GetBoolField(TEXT("ok")));
        }
        FString GiverCorpus;
        if(FParse::Value(FCommandLine::Get(),TEXT("UtilityBeltItemGiverCorpus="),GiverCorpus))
        {
            const FString GiverRoot=H->UserDirectory()/TEXT("Profiles")/MerchantReader.Id/TEXT("Library/r_itemgiver");
            const FString GiverWorld=GiverRoot/TEXT("worlds")/Session.ServerName;
            const TArray<FString> Folders={GiverWorld/TEXT("characters")/Player.Name,GiverWorld/TEXT("shared"),GiverRoot/TEXT("shared"),H->GetProfileFolder()};
            const TArray<FString> Inputs={TEXT("steel.utl"),TEXT("rares.utl"),TEXT("Teverea.utl"),TEXT("Kreavon.utl")};
            const TArray<FString> Labels={TEXT("Salvage"),TEXT("(T) Rare!"),TEXT("Metal"),TEXT("Stone")};
            const FString LookupName=TEXT("ub-fixture-")+FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".utl");
            auto& Files=IFileManager::Get();
            ON_SCOPE_EXIT {for(const FString& Folder:Folders)Files.Delete(*(Folder/LookupName),false);};
            for(int32 Index=0;Index<Folders.Num();++Index)
            {
                if(!TestTrue(TEXT("Create scoped ItemGiver fixture folder"),Files.MakeDirectory(*Folders[Index],true)))return false;
                if(!TestEqual(TEXT("Copy exact retail ItemGiver input"),Files.Copy(*(Folders[Index]/LookupName),*(GiverCorpus/Inputs[Index]),false),uint32(COPY_OK)))return false;
            }
            auto GiverRequest=[&](const FString& File)
            {
                MerchantReader.NextService=0;MerchantReader.PluginEvents.Reset();
                auto In=J(TEXT(R"({"requests":[{"id":"fixture","service":"import","operation":"convert","source":"itemgiver"}]})"));
                In->GetArrayField(TEXT("requests"))[0]->AsObject()->SetStringField(TEXT("name"),File);
                H->ApplyPluginServices(MerchantReader,In,Error);
                if(MerchantReader.PluginEvents.Num()==1)return MerchantReader.PluginEvents[0]->AsObject();
                AddError(TEXT("ItemGiver converter must return one response"));
                return J(TEXT(R"({"ok":false})"));
            };
            for(int32 Index=0;Index<Folders.Num();++Index)
            {
                const auto Result=GiverRequest(LookupName);
                if(!TestTrue(*FString::Printf(TEXT("ItemGiver scope %d converts"),Index),Result->GetBoolField(TEXT("ok"))))return false;
                const auto& Converted=Result->GetObjectField(TEXT("data"))->GetArrayField(TEXT("loot_rules"));
                if(!TestTrue(TEXT("ItemGiver returned complete rules"),!Converted.IsEmpty()))return false;
                TestEqual(TEXT("Highest available scope used"),Converted[0]->AsObject()->GetStringField(TEXT("label")).TrimStartAndEnd(),Labels[Index]);
                if(!TestTrue(TEXT("Remove only verified synthetic file before fallback"),Files.Delete(*(Folders[Index]/LookupName),true)))return false;
            }
            TestFalse(TEXT("Absence from all ItemGiver scopes is reported"),GiverRequest(LookupName)->GetBoolField(TEXT("ok")));
            TestFalse(TEXT("ItemGiver rejects relative filenames"),GiverRequest(TEXT("../")+LookupName)->GetBoolField(TEXT("ok")));
        }
        const auto Profile=Request(TEXT("autovendor"),72,0,TEXT("Smith.utl"));
        if(!TestTrue(TEXT("Character merchant profile converts"),Profile->GetBoolField(TEXT("ok"))))return false;
        TestEqual(TEXT("Exact merchant file wins before fallback"),Profile->GetStringField(TEXT("file")),FString(TEXT("Smith.utl")));
        const auto& Rules=Profile->GetObjectField(TEXT("data"))->GetArrayField(TEXT("loot_rules"));
        if(!TestEqual(TEXT("Returns converted value rule"),Rules.Num(),1))return false;
        const auto Fallback=Request(TEXT("autovendor"),72,0,TEXT("Missing.utl"));
        if(!TestTrue(TEXT("Merchant default resolves"),Fallback->GetBoolField(TEXT("ok"))))return false;
        TestEqual(TEXT("Reports actual fallback file"),Fallback->GetStringField(TEXT("file")),FString(TEXT("default.utl")));
        TestFalse(TEXT("Another merchant cannot resolve a profile"),Request(TEXT("autovendor"),73,0,TEXT("Smith.utl"))->GetBoolField(TEXT("ok")));
        for(int Index=0;Index<17;++Index)
        {
            FACEWorldObject Stock;Stock.Guid=200+Index;Stock.Name=TEXT("Ring");
            Stock.Value=Index==0?6:7;Stock.MaxStackSize=10;Stock.VendorQuantityAvailable=3;
            Session.VendorMerchandise.Add(Stock);
        }
        const auto First=Request(TEXT("vendor_stock_page"),72,0,TEXT(""));
        if(!TestTrue(TEXT("Reads open merchant stock"),First->GetBoolField(TEXT("ok"))))return false;
        const auto Data=First->GetObjectField(TEXT("data"));
        const auto& Rows=Data->GetArrayField(TEXT("stock"));
        if(!TestEqual(TEXT("Merchant page is limited to sixteen rows"),Rows.Num(),16))return false;
        TestEqual(TEXT("Reports total stock"),Data->GetNumberField(TEXT("total")),17.);
        TestEqual(TEXT("Stock row retains purchase limit"),Rows[0]->AsObject()->GetNumberField(TEXT("limit")),3.);
        TestEqual(TEXT("Displayed stock names are identical"),Rows[0]->AsObject()->GetStringField(TEXT("name")),Rows[1]->AsObject()->GetStringField(TEXT("name")));
        FACEPluginVM Matcher;
        if(!TestTrue(TEXT("Load real merchant rule evaluator"),Matcher.Load(TEXT("return function(s,p) return {match=lootmatch(p.rule,s.item,s,{})==true} end"),Error)))return false;
        auto ContextRule=MakeShared<FJsonObject>();ContextRule->SetObjectField(TEXT("rule"),Rules[0]->AsObject());
        for(int Index=0;Index<2;++Index)
        {
            auto Input=MakeShared<FJsonObject>();Input->SetObjectField(TEXT("item"),Rows[Index]->AsObject());
            TSharedPtr<FJsonObject> Result;
            if(!TestTrue(TEXT("Evaluate converted rule against real stock row"),Matcher.Step(Input,ContextRule,Result,Error)))return false;
            TestEqual(TEXT("Only matching value qualifies despite identical names"),Result->GetBoolField(TEXT("match")),Index==0);
        }
        const auto Next=Request(TEXT("vendor_stock_page"),72,16,TEXT(""));
        if(!TestTrue(TEXT("Reads second merchant page"),Next->GetBoolField(TEXT("ok"))))return false;
        const auto& LastRows=Next->GetObjectField(TEXT("data"))->GetArrayField(TEXT("stock"));
        if(!TestEqual(TEXT("One stock item remains"),LastRows.Num(),1))return false;
        TestEqual(TEXT("Continuation starts at requested index"),LastRows[0]->AsObject()->GetNumberField(TEXT("id")),216.);
        Session.VendorMerchandise.SetNum(2);
        TestFalse(TEXT("Stale offset after restock is rejected"),Request(TEXT("vendor_stock_page"),72,16,TEXT(""))->GetBoolField(TEXT("ok")));
        Session.OpenVendorGuid=73;
        TestFalse(TEXT("Previous merchant cannot be paged"),Request(TEXT("vendor_stock_page"),72,0,TEXT(""))->GetBoolField(TEXT("ok")));
        Session.OpenVendorGuid=0;
        TestFalse(TEXT("Closed merchant cannot be paged"),Request(TEXT("vendor_stock_page"),72,0,TEXT(""))->GetBoolField(TEXT("ok")));
    }
    C->OnChatMessage.Broadcast(TEXT("Early quest response"),TEXT(""),ACEChatMessageType::System);
    TestEqual(TEXT("Client feed records before first maintenance tick"),H->PluginChatEvents.Num(),1);
    H->RefreshAutomationData();H->TickCompanions();
    TestTrue(TEXT("Enabled companion starts automatically in world"),P->Running);
    {
        const auto PriorPermissions=P->Permissions;
        P->Permissions.AddUnique(TEXT("inventory"));
        Session.TradePartnerGuid=Rat.Guid;
        Session.TradeStamp=421.5;
        const auto Trade=H->CompanionSnapshot(*P)->GetObjectField(TEXT("trade"));
        TestEqual(TEXT("AutoTrade snapshot identifies the open partner"),Trade->GetNumberField(TEXT("partner")),double(Rat.Guid));
        TestEqual(TEXT("AutoTrade snapshot includes the registration stamp"),Trade->GetNumberField(TEXT("stamp")),421.5);
        auto Stale=J(TEXT(R"({"action":"trade_offer","target":12,"stamp":420.5,"item":15,"amount":1,"expected_count":1})"));
        TestFalse(TEXT("Earlier window for the same partner cannot submit an offer"),H->CompanionAction(*P,Stale,Error));
        Stale->SetStringField(TEXT("action"),TEXT("trade_split"));
        TestFalse(TEXT("Earlier window cannot split an inventory stack"),H->CompanionAction(*P,Stale,Error));
        Session.bTradePartnerAccepted=true;
        auto Token=ACEPluginTradeAcceptance::OfferToken(*C);
        TestTrue(TEXT("Matching session and partner acceptance authorize the frozen offer"),
            ACEPluginTradeAcceptance::CanAccept(*C,Token,421.5,Rat.Guid,true));
        TestFalse(TEXT("A mismatched registration stamp cannot authorize acceptance"),
            ACEPluginTradeAcceptance::CanAccept(*C,Token,422,Rat.Guid,true));
        Session.TradePartnerItems.Add(Rat.Guid);
        TestFalse(TEXT("Changed partner offer invalidates acceptance"),
            ACEPluginTradeAcceptance::CanAccept(*C,Token,421.5,Rat.Guid,true));
        Token=ACEPluginTradeAcceptance::OfferToken(*C);
        Session.WorldObjects[Rat.Guid].StackSize=4;
        TestFalse(TEXT("Changed offered quantity invalidates acceptance"),
            ACEPluginTradeAcceptance::CanAccept(*C,Token,421.5,Rat.Guid,true));
        Session.WorldObjects[Rat.Guid].StackSize=Rat.StackSize;
        Token=ACEPluginTradeAcceptance::OfferToken(*C);
        Session.TradeSelfItems.Add(Player.Guid);
        TestFalse(TEXT("A changed self offer invalidates acceptance"),
            ACEPluginTradeAcceptance::CanAccept(*C,Token,421.5,Rat.Guid,true));
        Session.TradeSelfItems.Reset();Session.TradePartnerItems.Reset();
        Session.bTradePartnerAccepted=false;
        TestFalse(TEXT("Partner allow-list cannot accept before the partner"),
            ACEPluginTradeAcceptance::CanAccept(*C,ACEPluginTradeAcceptance::OfferToken(*C),421.5,Rat.Guid,true));
        Session.TradePartnerGuid=0;
        Session.TradeStamp=0;
        P->Permissions=PriorPermissions;
    }
    {
        const auto Permissions=P->Permissions;
        P->Permissions.AddUnique(TEXT("chat_filter"));P->Permissions.AddUnique(TEXT("commands"));
        auto Rules=J(TEXT(R"({"chat_aliases":[{"id":"manual","pattern":"^/alias test$","eat":true}]})"));
        if(!TestTrue(TEXT("Companion accepts alias registration"),H->ApplyCompanionOutput(*P,Rules,Error)))return false;
        const int32 Before=P->PluginEvents.Num();
        C->SendChatMessage(TEXT("/alias test"));
        TestEqual(TEXT("Programmatic chat bypasses typed aliases"),P->PluginEvents.Num(),Before);
        TestTrue(TEXT("Typed command consumed by active session"),H->InterceptManualChat(TEXT("/ALIAS test")));
        TestEqual(TEXT("Typed command queues exactly one event"),P->PluginEvents.Num(),Before+1);
        P->PluginEvents.SetNum(Before);
        TestTrue(TEXT("Empty replacement unregisters aliases"),H->ApplyCompanionOutput(*P,J(TEXT(R"({"chat_aliases":[]})")),Error));
        TestFalse(TEXT("Unregistered alias passes through"),H->InterceptManualChat(TEXT("/alias test")));
        P->Permissions=Permissions;
    }

    {
        auto Second=MakeShared<FACEClientPlugin>();Second->Id=TEXT("schedule_fixture");Second->Name=TEXT("Schedule fixture");
        Second->Api=2;Second->Companion=true;Second->Running=Second->Enabled=true;
        Second->Player=P->Player;Second->Server=P->Server;Second->Profile=Empty;
        Second->VM=MakeShared<FACEPluginVM>();Second->UpdateInterval=4;
        Second->VM->Load(TEXT("return function() return {status='scheduled'} end"),Error);
        H->Plugins.Add(Second);P->NextDecision=0;Second->NextDecision=0;
        H->NextCompanionIndex=0;
        H->TickCompanions();
        TestTrue(TEXT("Only one due observer executes in a frame"),(P->NextDecision>0)!=(Second->NextDecision>0));
        H->TickCompanions();
        TestTrue(TEXT("The next observer runs on the next frame"),P->NextDecision>0&&Second->NextDecision>0);
        TestEqual(TEXT("Scheduled callback actually executes"),Second->Status,FString(TEXT("scheduled")));
        TestTrue(TEXT("Custom interval delays the next poll"),Second->NextDecision-FPlatformTime::Seconds()>3.8);
        H->Plugins.Remove(Second);
    }
    auto UCM=H->Find(TEXT("ucm"));H->SetEnabled(TEXT("ucm"),true);TestTrue(TEXT("UCM starts alongside companion"),H->Start(TEXT("ucm")));
    TestTrue(TEXT("Starting UCM does not stop companion"),P->Running);
    H->MovementOwner=TEXT("ucm");H->FastCastOwner=TEXT("ucm");
    H->Stop(P->Id);TestTrue(TEXT("Stopping companion leaves UCM running and movement owned"),UCM->Running&&H->MovementOwner==TEXT("ucm")&&H->FastCastOwner==TEXT("ucm"));
    H->Start(P->Id);H->Stop(TEXT("ucm"));
    TestTrue(TEXT("UCM stop leaves tracker running"),P->Running);
    C->OnChatMessage.Broadcast(TEXT("You have killed 12 of 50 Red Rats."),TEXT(""),ACEChatMessageType::System);
    auto Snapshot=H->CompanionSnapshot(*P);TestEqual(TEXT("Quest chat works with UCM stopped"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),1);
    TestEqual(TEXT("Raw chat preserved"),Snapshot->GetArrayField(TEXT("chat_events"))[0]->AsObject()->GetStringField(TEXT("raw_text")),FString(TEXT("You have killed 12 of 50 Red Rats.")));
    TestTrue(TEXT("Chat drained independently per companion"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
    H->Stop(P->Id);H->Start(P->Id);TestTrue(TEXT("Stop/start does not redeliver consumed chat"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
    H->Stop(P->Id);P->ChatHistory=false;
    for(int32 I=0;I<300;++I)C->OnChatMessage.Broadcast(TEXT("Before restart"),TEXT(""),6);
    H->Start(P->Id);
    TestTrue(TEXT("History opt-out starts at newest chat on restart"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
    C->OnChatMessage.Broadcast(TEXT("After restart"),TEXT(""),6);
    TestEqual(TEXT("History opt-out still delivers new messages"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).Num(),1);
    P->ChatHistory=true;
    for(int I=0;I<140;++I)C->OnChatMessage.Broadcast(TEXT("quest line"),TEXT(""),ACEChatMessageType::System);
    Snapshot=H->CompanionSnapshot(*P);TestEqual(TEXT("Lua batch stays bounded"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),128);
    TestFalse(TEXT("140-line burst no longer overflows"),Snapshot->GetBoolField(TEXT("chat_gap")));
    TestEqual(TEXT("Unconsumed burst is pending"),Snapshot->GetNumberField(TEXT("chat_pending")),12.);
    Snapshot=H->CompanionSnapshot(*P);TestEqual(TEXT("Next callback receives the rest"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),12);
    TestFalse(TEXT("Last page clears backlog flag"),Snapshot->GetBoolField(TEXT("chat_more")));
    {
        // ACE emits a separate SystemChat for every quest, all before the next
        // Lua callback. Exercise the actual VM and two independent readers.
        FACEClientPlugin Slow;Slow.Permissions={TEXT("chat")};Slow.ChatCursor=P->ChatCursor;
        const FString Source=TEXT("local count=0; return function(s) assert(not s.chat_gap); for _,e in ipairs(s.chat_events) do count=count+1; assert(tonumber(string.sub(e.raw_text,6,10))==count); end; return {status=tostring(count)} end");
        FACEPluginVM FastVM,SlowVM;TestTrue(TEXT("Burst readers load"),FastVM.Load(Source,Error)&&SlowVM.Load(Source,Error));
        auto ReceiveQuest=[&](int32 I){C->OnChatMessage.Broadcast(FString::Printf(TEXT("quest%05d - 1 solves (1234567890)\"Quest message\" -1 0"),I),TEXT(""),ACEChatMessageType::System);};
        for(int32 I=1;I<=20000;++I)ReceiveQuest(I);
        auto Drain=[&](FACEClientPlugin& Reader,FACEPluginVM& ReaderVM,int32 Expected)
        {
            TSharedPtr<FJsonObject> Result;
            for(int32 Page=0;Page<200;++Page)
            {
                const auto Batch=H->CompanionSnapshot(Reader);const auto& Events=Batch->GetArrayField(TEXT("chat_events"));
                if(!TestTrue(TEXT("Burst page stays within the Lua event budget"),Events.Num()<=128))return false;
                if(!TestTrue(TEXT("Quest parser receives every line once, in order, within VM limits"),ReaderVM.Step(Batch,Empty,Result,Error)))
                {AddError(Error);return false;}
                if(!Events.IsEmpty())TestEqual(TEXT("Cursor ends at delivered page, not latest receipt"),Batch->GetNumberField(TEXT("chat_serial")),Events.Last()->AsObject()->GetNumberField(TEXT("serial")));
                TestEqual(TEXT("Latest received serial remains visible while paging"),Batch->GetNumberField(TEXT("chat_latest_serial")),double(H->PluginChatSerial));
                if(!Batch->GetBoolField(TEXT("chat_more")))
                {
                    TestEqual(TEXT("Complete quest burst delivered"),Result->GetStringField(TEXT("status")),FString::FromInt(Expected));
                    TestTrue(TEXT("Draining never redelivers the last page"),H->CompanionSnapshot(Reader)->GetArrayField(TEXT("chat_events")).IsEmpty());return true;
                }
            }
            AddError(TEXT("Quest burst failed to drain"));return false;
        };
        if(!Drain(*P,FastVM,20000))return false;
        ReceiveQuest(20001);
        if(!Drain(Slow,SlowVM,20001)||!Drain(*P,FastVM,20001))return false;
        for(int32 I=0;I<ACEPluginChatLimits::RetainedEvents+5;++I)C->OnChatMessage.Broadcast(TEXT("overflow"),TEXT(""),ACEChatMessageType::System);
        TestEqual(TEXT("Native retention has a fixed event ceiling"),H->PluginChatEvents.Num(),ACEPluginChatLimits::RetainedEvents);
        Snapshot=H->CompanionSnapshot(*P);
        TestTrue(TEXT("Actual backlog loss reports a gap"),Snapshot->GetBoolField(TEXT("chat_gap")));
        TestEqual(TEXT("Exact lost event count reported"),Snapshot->GetNumberField(TEXT("chat_dropped")),5.);
        while(Snapshot->GetBoolField(TEXT("chat_more")))
        {Snapshot=H->CompanionSnapshot(*P);TestFalse(TEXT("A gap is reported only on the affected page"),Snapshot->GetBoolField(TEXT("chat_gap")));}
        const FString LongLine=FString::ChrN(4096,TCHAR(0x754C));
        for(int32 I=0;I<600;++I)C->OnChatMessage.Broadcast(LongLine,TEXT(""),ACEChatMessageType::System);
        TestTrue(TEXT("Long Unicode bursts obey native byte budget"),H->PluginChatTextBytes<=ACEPluginChatLimits::RetainedTextBytes&&H->PluginChatEvents.Num()<600);
        Snapshot=H->CompanionSnapshot(*P);TestTrue(TEXT("Byte-budget overflow is also reported"),Snapshot->GetBoolField(TEXT("chat_gap")));
        TestEqual(TEXT("Long Unicode messages are paged by UTF-8 bytes"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),2);
        FACEPluginVM LongVM;LongVM.Load(TEXT("return function(s) for _,e in ipairs(s.chat_events) do assert(#e.raw_text==12288) end; return {} end"),Error);
        TSharedPtr<FJsonObject> Result;
        TestTrue(TEXT("Unicode page fits real Lua heap"),LongVM.Step(Snapshot,Empty,Result,Error));
        // Leave this backlog pending to verify character/server isolation below.
    }
    TestTrue(TEXT("Companion output accepted"),H->ApplyCompanionOutput(*P,Output,Error));H->FlushPluginState(*P);
    TestTrue(TEXT("State saved"),IFileManager::Get().FileExists(*P->StatePath)&&!P->StateDirty);
    H->Stop(P->Id);H->Start(P->Id);TestEqual(TEXT("Stop/start restores quest count"),P->SavedState->GetObjectField(TEXT("quest"))->GetNumberField(TEXT("count")),12.);
    const FString FirstPath=P->StatePath;H->Stop(P->Id);Session.ServerName=TEXT("Another server");H->Start(P->Id);
    TestTrue(TEXT("Server-scoped state isolated"),P->StatePath!=FirstPath&&!P->SavedState->HasField(TEXT("quest")));
    TestTrue(TEXT("Changing servers clears the unread chat backlog and byte accounting"),H->PluginChatEvents.IsEmpty()&&H->PluginChatTextBytes==0&&H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
    H->Stop(P->Id);Session.ServerName=TEXT("Companion Test");Session.PlayerGuid++;H->Start(P->Id);
    TestTrue(TEXT("Character-scoped state isolated"),P->StatePath!=FirstPath&&!P->SavedState->HasField(TEXT("quest")));
    H->Stop(P->Id);Session.PlayerGuid--;H->Start(P->Id);
    TestEqual(TEXT("Original character restores persisted state"),P->SavedState->GetObjectField(TEXT("quest"))->GetNumberField(TEXT("count")),12.);
    TestTrue(TEXT("UI restored"),H->ApplyCompanionOutput(*P,Output,Error));
    TestTrue(TEXT("Click selects current nearby object"),H->ClickPluginRow(P->Id,TEXT("target")));TestEqual(TEXT("Game selection updated"),C->GetSelectedObject().Guid,12);
    auto SelectSelf = J(TEXT(R"({"action":"select"})"));
    SelectSelf->SetNumberField(TEXT("target"), uint32(Player.Guid));
    TestTrue(TEXT("Companion selects the current character without a world-position sample"), H->CompanionAction(*P, SelectSelf, Error));
    TestEqual(TEXT("Self-selection reaches the game session"), C->GetSelectedObject().Guid, Player.Guid);
    Session.WorldObjects.Remove(12);TestFalse(TEXT("Stale click cannot select removed object"),H->ClickPluginRow(P->Id,TEXT("target")));Session.WorldObjects.Add(12,Rat);
    TestFalse(TEXT("Unknown row rejected"),H->ClickPluginRow(P->Id,TEXT("absent")));
    TestTrue(TEXT("Duplicate rows rejected"),!H->ApplyCompanionOutput(*P,J(TEXT(R"({"ui":[{"id":"x","text":"a"},{"id":"x","text":"b"}]})")),Error));
    auto Markers=J(TEXT(R"({"markers":[{"id":12,"shape":"arrow","color":"green"}],"action":"waypoint","target":12})"));
    H->SetWaypointOption(TEXT("arrow"),false);
    TestTrue(TEXT("Markers and waypoint accepted"),H->ApplyCompanionOutput(*P,Markers,Error));TestEqual(TEXT("Visible marker exists"),H->GetPluginMarkers().Num(),1);
    H->NextPluginMarkerDraw=0;H->DrawPluginMarkers();
    TestTrue(TEXT("World marker creates packaged-game geometry"),H->PluginMarkerMesh&&H->PluginMarkerMesh->GetProcMeshSection(0)&&H->PluginMarkerMesh->GetProcMeshSection(0)->ProcVertexBuffer.Num()>0);
    if(H->PluginMarkerMesh)TestEqual(TEXT("Markers cannot block movement"),H->PluginMarkerMesh->GetCollisionEnabled(),ECollisionEnabled::NoCollision);
    FVector2D Destination;uint32 LB=0;TestTrue(TEXT("Waypoint destination set"),H->GetWaypoint(Destination,LB));
    TestFalse(TEXT("Background plugin waypoint leaves the player's arrow hidden"),H->WaypointOption(TEXT("arrow")));
    Session.WorldObjects[12].bDying=true;TestTrue(TEXT("Dead object markers disappear"),H->GetPluginMarkers().IsEmpty());Session.WorldObjects[12].bDying=false;
    auto Peer=MakeShared<FACEClientPlugin>();Peer->Id=TEXT("peer");Peer->Companion=true;Peer->Running=true;Peer->Enabled=true;Peer->Permissions={TEXT("messaging")};H->Plugins.Add(Peer);
    {
        const FString Dir = Root / TEXT("ReloadFixture");
        IFileManager::Get().MakeDirectory(*Dir, true);
        const FString Script = Dir / TEXT("main.lua");
        auto UB = MakeShared<FACEClientPlugin>();
        UB->Id = TEXT("utilitybelt");
        UB->Directory = Dir;
        UB->Enabled = UB->Companion = true;
        UB->Profile = MakeShared<FJsonObject>();
        UB->Permissions.Add(TEXT("state"));
        H->Plugins.Insert(UB, 0);
        FFileHelper::SaveStringToFile(TEXT("return function() return {status='original'} end"), *Script);
        if (!TestTrue(TEXT("Start isolated reload fixture"), H->StartCompanion(*UB))) return false;
        auto OriginalVM = UB->VM;
        UB->SavedState->SetNumberField(TEXT("count"), 12); UB->StateDirty=true;
        UB->Provides.Add(TEXT("global_variables"));
        UB->PublishedGlobals=J(TEXT(R"({"fromBelt":41,"deleteThis":1})"));
        auto Changes=J(TEXT(R"({"rows":[{"key":"fromMeta","value":17,"remove":false},{"key":"deleteThis","remove":true}]})"));
        if(!TestTrue(TEXT("UCM character edits apply"),H->ApplyMetaPVarEdits(*UB,Changes->GetArrayField(TEXT("rows")),Error)))return false;
        TestTrue(TEXT("Edits are visible at once"),UB->PublishedGlobals->GetNumberField(TEXT("fromMeta"))==17&&UB->PublishedGlobals->GetNumberField(TEXT("fromBelt"))==41&&!UB->PublishedGlobals->HasField(TEXT("deleteThis")));
        const auto SetEvent=UB->PluginEvents.Num()?UB->PluginEvents.Last()->AsObject():nullptr;
        TestTrue(TEXT("Provider receives the edit as an event"),SetEvent&&SetEvent->GetStringField(TEXT("type"))==TEXT("global_variables_set")&&SetEvent->GetNumberField(TEXT("revision"))==1&&SetEvent->GetArrayField(TEXT("edits")).Num()==2);
        TestTrue(TEXT("Stale provider copy is accepted as output"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"global_variables":{"values":{"fromBelt":41},"revision":0}})")),Error));
        TestTrue(TEXT("Stale provider copy does not undo the edit"),UB->PublishedGlobals->HasField(TEXT("fromMeta")));
        TestTrue(TEXT("Provider copy with the edit's revision replaces"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"global_variables":{"values":{"fromBelt":42,"fromMeta":17},"revision":1}})")),Error)&&UB->PublishedGlobals->GetNumberField(TEXT("fromBelt"))==42);
        TestFalse(TEXT("ucm_options rejects unknown keys"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"ucm_options":{"other":true}})")),Error));
        TestFalse(TEXT("Gear observer needs inventory permission"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"ucm_options":{"gear_observer":true}})")),Error));
        TestTrue(TEXT("Expression engine option applies"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"ucm_options":{"expression_engine":true}})")),Error)&&UB->UCMExpressionEngine);
        TestFalse(TEXT("World rendering request needs ui permission"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"suspend_world_rendering":true})")),Error));
        UB->Permissions.Add(TEXT("ui"));
        TestTrue(TEXT("Unfocused world rendering request applies"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"suspend_world_rendering":"unfocused"})")),Error)&&UB->SuspendWorldRendering==2);
        TestFalse(TEXT("Unknown world rendering mode is rejected"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"suspend_world_rendering":"sometimes"})")),Error));
        TestFalse(TEXT("Window ids are validated"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"windows":[{"id":"Bad Id","ui":[]}]})")),Error));
        TestFalse(TEXT("Window ids are unique"),H->ApplyCompanionOutput(*UB,J(TEXT(R"({"windows":[{"id":"a","ui":[]},{"id":"a","ui":[]}]})")),Error));
        const TCHAR* WindowJson=TEXT(R"({"windows":[{"id":"leaftide","title":"Leaftide","ui":[{"type":"button","id":"ilt_go","text":"Go"},{"type":"checkbox","id":"ilt_box","text":"Box","value":false}]}]})");
        if(!TestTrue(TEXT("Extra window applies"),H->ApplyCompanionOutput(*UB,J(WindowJson),Error)&&UB->Views.Num()==1&&UB->FindView(TEXT("leaftide"))&&UB->FindView(TEXT("leaftide"))->Title==TEXT("Leaftide")))
            AddError(Error);
        else
        {
            const uint32 ViewRevision=UB->FindView(TEXT("leaftide"))->Revision;
            TestTrue(TEXT("Unchanged window keeps its revision"),H->ApplyCompanionOutput(*UB,J(WindowJson),Error)&&UB->FindView(TEXT("leaftide"))->Revision==ViewRevision);
            UB->PluginEvents.Reset();
            TestTrue(TEXT("Window click reaches the plugin with its view"),H->ClickPluginRow(UB->Id,TEXT("ilt_go"))&&UB->PluginEvents.Num()&&UB->PluginEvents.Last()->AsObject()->GetStringField(TEXT("view"))==TEXT("leaftide"));
            TestTrue(TEXT("Window control change updates that window"),H->ChangePluginControl(UB->Id,TEXT("ilt_box"),MakeShared<FJsonValueBoolean>(true))&&UB->FindView(TEXT("leaftide"))->Revision!=ViewRevision);
            TestTrue(TEXT("Omitted windows stay; an empty list removes them"),H->ApplyCompanionOutput(*UB,J(TEXT("{}")),Error)&&UB->Views.Num()==1
                &&H->ApplyCompanionOutput(*UB,J(TEXT(R"({"windows":[]})")),Error)&&UB->Views.IsEmpty());
            H->ApplyCompanionOutput(*UB,J(WindowJson),Error);
        }
        H->StopCompanion(*UB,TEXT("Restart persistence fixture"));
        TestTrue(TEXT("Stop clears published hooks"),!UB->PublishedGlobals&&!UB->SuspendWorldRendering&&!UB->UCMExpressionEngine&&UB->Views.IsEmpty());
        UB->Permissions.Remove(TEXT("ui"));
        if(!TestTrue(TEXT("Restart isolated UB character store"),H->StartCompanion(*UB)))return false;
        OriginalVM=UB->VM;
        UB->StateDirty = true;
        FFileHelper::SaveStringToFile(TEXT("return function("), *Script);
        TestFalse(TEXT("Invalid replacement script rejects reload"), H->RunPluginCommand(TEXT("utilitybelt reload")));
        TestTrue(TEXT("Failed reload retains the running VM"), UB->Running && UB->VM == OriginalVM);
        FFileHelper::SaveStringToFile(TEXT("return function(s) return {status='reloaded'} end"), *Script);
        TestTrue(TEXT("Reload command accepts corrected script"), H->RunPluginCommand(TEXT("utilitybelt reload")));
        TestTrue(TEXT("Reload installs a fresh VM"), UB->Running && UB->VM != OriginalVM);
        TestTrue(TEXT("Reload saves character state and keeps peer running"), !UB->StateDirty && UB->SavedState->GetNumberField(TEXT("count")) == 12 && Peer->Running);
        TestTrue(TEXT("Stop command ignores case"), H->RunPluginCommand(TEXT("utilitybelt Stop")) && !UB->Running && H->Notice.StartsWith(TEXT("Stopped")));
        TestFalse(TEXT("Commands to a stopped companion fail"), H->RunPluginCommand(TEXT("utilitybelt hello")));
        TestTrue(TEXT("Start command ignores case"), H->RunPluginCommand(TEXT("utilitybelt START")) && UB->Running);
        TestTrue(TEXT("A successful start doesn't repeat the last failure"), H->Notice.StartsWith(TEXT("Started")));
        H->StopCompanion(*UB, TEXT("Fixture complete"));
        H->Plugins.Remove(UB);
    }
    TestTrue(TEXT("Message accepted"),H->ApplyCompanionOutput(*P,J(TEXT(R"({"messages":[{"to":"peer","topic":"kill","text":"12"}]})")),Error));
    TestEqual(TEXT("Native sender cannot be spoofed"),Peer->PluginEvents[0]->AsObject()->GetStringField(TEXT("sender")),P->Id);
    for(int I=0;I<80;++I)H->ApplyCompanionOutput(*P,J(TEXT(R"({"messages":[{"to":"peer","topic":"kill","text":"12"}]})")),Error);
    TestEqual(TEXT("Message inbox bounded"),Peer->PluginEvents.Num(),64);
    TestTrue(TEXT("Local command routed"),H->RunPluginCommand(TEXT("test_tracker\t  reset")));Snapshot=H->CompanionSnapshot(*P);
    TestTrue(TEXT("Local command arrives as event"),Snapshot->GetArrayField(TEXT("events")).ContainsByPredicate([](const auto& V){return V->AsObject()->GetStringField(TEXT("type"))==TEXT("command");}));
    TArray<FString> Issues;auto Compiled=ACEVTProfile::CompileCommand(TEXT("/acueplugin test_tracker from_meta"),Issues);
    TestTrue(TEXT("Native meta compiler accepts companion command"),Issues.IsEmpty()&&Compiled->GetStringField(TEXT("op"))==TEXT("plugin"));
    auto Legacy=ACEVTProfile::CompileCommand(TEXT("/plugin test_tracker from_meta"),Issues);
    TestTrue(TEXT("Saved companion command uses the same adapter"),Issues.IsEmpty()&&Legacy->GetStringField(TEXT("op"))==TEXT("plugin")&&Legacy->GetStringField(TEXT("source_command"))==Compiled->GetStringField(TEXT("source_command")));
    auto& AliasResolver=ACEClientChatCommands::PluginChatAliasResolver();const auto SavedResolver=AliasResolver;
    AliasResolver=[](const FString& A){return A.Equals(TEXT("ub"),ESearchCase::IgnoreCase)?FString(TEXT("utilitybelt")):FString();};
    ON_SCOPE_EXIT{AliasResolver=SavedResolver;};
    const FString MaxPayload = FString::ChrN(512, TCHAR('x'));
    const auto RetailUB = ACEVTProfile::CompileCommand(TEXT("/UB ") + MaxPayload, Issues);
    TestTrue(TEXT("Imported /ub accepts the full companion payload"), Issues.IsEmpty()
        && RetailUB->GetStringField(TEXT("op")) == TEXT("plugin")
        && RetailUB->GetStringField(TEXT("text")) == TEXT("utilitybelt ") + MaxPayload);
    for (const TCHAR* Input : {TEXT("@UB mexec @nested"), TEXT("\uFF20ub mexec @nested")})
    {
        TArray<FString> AliasIssues;
        const auto Command = ACEVTProfile::CompileCommand(Input, AliasIssues);
        TestTrue(TEXT("Retail at-sign prefix routes to UtilityBelt and preserves nested text"),
            AliasIssues.IsEmpty() && Command->GetStringField(TEXT("op")) == TEXT("plugin")
            && Command->GetStringField(TEXT("text")) == TEXT("utilitybelt mexec @nested"));
    }
    TArray<FString> OverflowIssues;
    ACEVTProfile::CompileCommand(TEXT("/ub ") + MaxPayload + TEXT("x"), OverflowIssues);
    TestTrue(TEXT("Oversized companion payload is rejected during import"), !OverflowIssues.IsEmpty());
    P->Permissions.Add(TEXT("commands"));
    FACEPluginVM OptionsVM;
    const FString OptionsScript = TEXT(R"(return function()
        assert(ucmoptionvalue("EnableCombat",1) == "true" and ucmoptionvalue("EnableCombat",2) == "false")
        assert(tonumber(ucmoptionvalue("RingDistance",0.25)) == 0.25)
        assert(tonumber(ucmoptionvalue("SpellCompMin-Critical", 12)) == 12)
        assert(tonumber(ucmoptionvalue("SpellCompMin-Critical", 2.5)) == 2)
        assert(tonumber(ucmoptionvalue("IdleCraftCount_HealthKits", 3.5)) == 4)
        assert(tonumber(ucmoptionvalue("SpellCompMin-Normal", 2.500000000001)) == 3)
        assert(tonumber(ucmoptionvalue("SpellCompMin-Idle", -0.5)) == 0)
        assert(tonumber(ucmoptionvalue("SpellCompMin-Idle", 10000.5)) == 10000)
        assert(ucmoptionvalue("SpellCompMin-Idle", 10000.51) == nil)
        assert(tonumber(ucmoptionvalue("IdleCraftCount_HealthKits", 3)) == 3)
        assert(ucmoptionvalue("EnableCombat;quit", 1) == nil)
        assert(ucmtextoptionvalue("BuffProfile-Prots", "af") == "AF")
        assert(ucmtextoptionvalue("BuffProfile-Banes", "none") == "NONE")
        assert(ucmtextoptionvalue("BuffProfile-Prots", "AX") == nil)
        assert(ucmoptionvalue("UnknownFixtureOption",1) == nil)
        return {}
    end)");
    if (!OptionsVM.Load(OptionsScript,Error) || !OptionsVM.Step(Empty,Empty,Output,Error)) { AddError(Error); return false; }
    auto Items=H->Find(TEXT("itemtools"));const bool ItemsEnabled=Items&&Items->Enabled;if(Items)Items->Enabled=true;
    for(const TCHAR* Text:{TEXT("/acueucm help"),TEXT("/ucm help"),TEXT("/acueitems stop"),TEXT("/items stop"),TEXT("/it stop")})
    {
        P->NextCommand=0;auto Action=MakeShared<FJsonObject>();Action->SetStringField(TEXT("action"),TEXT("command"));Action->SetStringField(TEXT("text"),Text);
        TestTrue(*(FString(TEXT("Companion command bridge accepts "))+Text),H->CompanionAction(*P,Action,Error));
    }
    if(Items)Items->Enabled=ItemsEnabled;
    FString UCMSource;FFileHelper::LoadFileToString(UCMSource,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    FACEPluginVM MetaVM;TestTrue(TEXT("UCM meta fixture loads"),MetaVM.Load(UCMSource,Error));
    auto MetaProfile=J(TEXT(R"({"buffing":false,"combat":"off","navigation":false,"looting":false,"recovery":false,"meta_enabled":true})"));
    MetaProfile->SetArrayField(TEXT("ucm_commands"),{MakeShared<FJsonValueObject>(Compiled)});
    TestTrue(TEXT("UCM queues native plugin command"),MetaVM.Step(H->Snapshot(),MetaProfile,Output,Error));
    if(TestTrue(TEXT("UCM emitted plugin intent"),Output&&Output->GetStringField(TEXT("action"))==TEXT("plugin_command")))H->Execute(*UCM,Output);
    TestTrue(TEXT("Meta command reaches companion inbox"),P->PluginEvents.ContainsByPredicate([](const auto& V){FString Text;V->AsObject()->TryGetStringField(TEXT("text"),Text);return Text==TEXT("from_meta");}));
    auto StateAction=J(TEXT(R"({"action":"set_meta_state","meta_state":"Restock Supplies"})"));
    TestFalse(TEXT("Stopped UCM rejects a state change"),H->CompanionAction(*P,StateAction,Error));
    if (!TestTrue(TEXT("Start UCM for the state transition"),H->Start(TEXT("ucm")))) return false;
    if (!TestTrue(TEXT("Running UCM accepts the companion state request"),H->CompanionAction(*P,StateAction,Error))) return false;
    MetaProfile->SetArrayField(TEXT("vt_meta"),{});
    MetaProfile->SetArrayField(TEXT("ucm_commands"),H->UCMCommands);
    H->UCMCommands.Reset();
    if (!TestTrue(TEXT("UCM processes its queued state request"),MetaVM.Step(H->Snapshot(),MetaProfile,Output,Error))) return false;
    H->Execute(*UCM,Output);
    TestEqual(TEXT("UCM reports the state requested by the companion"),UCM->MetaState,FString(TEXT("Restock Supplies")));
    H->Stop(TEXT("ucm"));
    // Restore state-bearing output for the permission checks below.
    VM.Step(Empty,Empty,Output,Error);
    P->Permissions.Remove(TEXT("chat"));P->Permissions.Remove(TEXT("state"));P->Permissions.Remove(TEXT("waypoint"));
    TestTrue(TEXT("No chat permission means no chat"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
    TestFalse(TEXT("No state permission rejects state"),H->ApplyCompanionOutput(*P,Output,Error));
    TestFalse(TEXT("No waypoint permission rejects action"),H->CompanionAction(*P,J(TEXT(R"({"action":"waypoint","target":12})")),Error));
    TestFalse(TEXT("Companion cannot cast or acquire movement ownership"),H->CompanionAction(*P,J(TEXT(R"({"action":"cast","spell":1})")),Error));
    P->Permissions.Append({TEXT("state"),TEXT("chat"),TEXT("waypoint")});
    Peer->Running=false;
    const FString Base=IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir();
    for(const TCHAR* Example:{TEXT("kill_tracker"),TEXT("vsense")})
    {
        FString Source,ProfileText;FFileHelper::LoadFileToString(Source,*(Base/TEXT("Docs/Plugins/Examples")/Example/TEXT("main.lua")));
        FFileHelper::LoadFileToString(ProfileText,*(Base/TEXT("Docs/Plugins/Examples")/Example/TEXT("default.json")));
        FACEPluginVM ExampleVM;TestTrue(TEXT("Shipped example loads"),ExampleVM.Load(Source,Error));
        C->OnChatMessage.Broadcast(TEXT("You have killed 12 of 50 Red Rats."),TEXT(""),ACEChatMessageType::System);
        Snapshot=H->CompanionSnapshot(*P);const bool Stepped=ExampleVM.Step(Snapshot,J(*ProfileText),Output,Error);
        TestTrue(*FString::Printf(TEXT("Shipped %s example runs on native snapshot: %s"),Example,*Error),Stepped);
        TestTrue(TEXT("Shipped example output accepted"),Output&&H->ApplyCompanionOutput(*P,Output,Error));
    }
    if(FApp::CanEverRender())
    {
        const float OriginalScale=ACERuntimeOptions::Get(TEXT("PluginTextScale"));
        ON_SCOPE_EXIT{ACERuntimeOptions::Set(TEXT("PluginTextScale"),OriginalScale);};
        TestTrue(TEXT("DAT available for plugin text scaling"),GI->GetSubsystem<UACEDatSubsystem>()->LoadDatDirectory(ACETestDatDirectory()));
        ACERuntimeOptions::Set(TEXT("PluginTextScale"),1.f);
        H->ApplyCompanionOutput(*P,J(TEXT(R"({"ui":[{"id":"rat","text":"Red Rat - 5 m","action":"select","target":12},{"id":"progress","text":"Kill task: 12 / 50"},{"id":"nav","text":"Point arrow to nearest Red Rat","action":"waypoint","target":12}]})")),Error);
        FWidgetRenderer Renderer(false,true);auto Panel=H->MakePanel(P->Id);const FVector2D Size(540,720);auto* Target=FWidgetRenderer::CreateTargetFor(Size,TF_Bilinear,true);
        for(int I=0;I<3;++I){Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TSharedPtr<SACEPluginText> Label,ButtonLabel;
        TFunction<void(TSharedRef<SWidget>)> FindLabel=[&](TSharedRef<SWidget> Widget)
        {
            if(Widget->GetType()==TEXT("SACEPluginText"))
            {
                auto Text=StaticCastSharedRef<SACEPluginText>(Widget);
                if(Text->GetText().ToString()==TEXT("Kill task: 12 / 50"))Label=Text;
                if(Text->GetText().ToString()==TEXT("Red Rat - 5 m"))ButtonLabel=Text;
            }
            auto* Children=Widget->GetChildren();for(int32 I=0;I<Children->Num();++I)FindLabel(Children->GetChildAt(I));
        };
        FindLabel(Panel);
        if(TestTrue(TEXT("Lua label found in live companion tree"),Label.IsValid()))
        {
            const float OriginalFont=Label->GetFont().Size;const float OriginalHeight=Label->GetDesiredSize().Y;
            ACERuntimeOptions::Set(TEXT("PluginTextScale"),2.f);
            for(int I=0;I<4;++I){Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
            TestEqual(TEXT("Existing Lua label adopts 200% font without rebuild"),Label->GetFont().Size,OriginalFont*2.f);
            TestTrue(TEXT("Layout reserves space for enlarged Lua text"),Label->GetDesiredSize().Y>=OriginalHeight*1.9f);
            if(TestTrue(TEXT("Lua action label found"),ButtonLabel.IsValid()))
                TestTrue(TEXT("Short enlarged button label uses the available row width"),ButtonLabel->GetDesiredSize().Y<60.f);
            ACERuntimeOptions::Set(TEXT("PluginTextScale"),.75f);
            for(int I=0;I<3;++I){Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
            TestEqual(TEXT("Existing Lua label shrinks without compounding"),Label->GetFont().Size,OriginalFont*.75f);
            ACERuntimeOptions::Set(TEXT("PluginTextScale"),1.f);
        }
        auto Input=SNew(SACEPluginEditableTextBox).Font(FACEPluginStyle::NativeFont("Regular",15)).Text(FText::FromString(TEXT("Unsaved draft")));
        auto Number=SNew(SACEPluginSpinBox<double>).Font(FACEPluginStyle::NativeFont("Regular",15)).Value(42.);
        auto Editor=SNew(SACEPluginMultiLineEditableTextBox).Font(FACEPluginStyle::NativeFont("Regular",15)).Text(FText::FromString(TEXT("First command\nSecond command")));
        auto CheckControls=[&](){for(const TSharedRef<SWidget>& Control:{StaticCastSharedRef<SWidget>(Input),StaticCastSharedRef<SWidget>(Number),StaticCastSharedRef<SWidget>(Editor)})
            for(int I=0;I<3;++I){Renderer.DrawWidget(Target,Control,Size,0);FlushRenderingCommands();}};
        CheckControls();const float InputHeight=Input->GetDesiredSize().Y,NumberHeight=Number->GetDesiredSize().Y,EditorHeight=Editor->GetDesiredSize().Y;
        ACERuntimeOptions::Set(TEXT("PluginTextScale"),2.f);CheckControls();
        TestTrue(TEXT("Editable fields reserve enlarged font height"),Input->GetDesiredSize().Y>InputHeight+8);
        TestTrue(TEXT("Numeric fields reserve enlarged font height"),Number->GetDesiredSize().Y>NumberHeight+8);
        TestTrue(TEXT("Multiline editors reserve enlarged line height"),Editor->GetDesiredSize().Y>EditorHeight+8);
        TestEqual(TEXT("Scaling preserves unsaved input"),Input->GetText().ToString(),FString(TEXT("Unsaved draft")));
        TestEqual(TEXT("Scaling preserves numeric input"),Number->GetValue(),42.);
        TestEqual(TEXT("Scaling preserves unsaved multiline input"),Editor->GetText().ToString(),FString(TEXT("First command\nSecond command")));
        for(int I=0;I<3;++I){Renderer.DrawWidget(Target,Panel,Size,0);FlushRenderingCommands();}
        TArray<FColor> Pixels;FReadSurfaceDataFlags Flags;Flags.SetLinearToGamma(false);Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels,Flags);
        TArray64<uint8> Png;FImageUtils::PNGCompressImageArray(540,720,Pixels,Png);FFileHelper::SaveArrayToFile(Png,*(FPaths::ProjectSavedDir()/TEXT("Companion-panel.png")));Target->ReleaseResource();
    }
    H->TickCompanions();C->OnChatMessage.Broadcast(TEXT("Unread before logout"),TEXT(""),ACEChatMessageType::System);
    Session.State=EACESessionState::CharacterSelect;H->TickCompanions();
    TestFalse(TEXT("Logout stops companion"),P->Running);TestTrue(TEXT("Logout clears UI and markers"),P->PanelRows.IsEmpty()&&H->GetPluginMarkers().IsEmpty());
    TestTrue(TEXT("Logout drops pending chat and resets reader cursor"),H->PluginChatEvents.IsEmpty()&&P->ChatCursor==H->PluginChatSerial);
    Session.State=EACESessionState::InWorld;H->TickCompanions();
    Snapshot=H->CompanionSnapshot(*P);TestFalse(TEXT("Same-character relog does not leave a phantom backlog"),Snapshot->GetBoolField(TEXT("chat_more")));
    C->OnChatMessage.Broadcast(TEXT("New login quest"),TEXT(""),ACEChatMessageType::System);Snapshot=H->CompanionSnapshot(*P);
    TestFalse(TEXT("Old unread pages are not reported as overflow on relog"),Snapshot->GetBoolField(TEXT("chat_gap")));
    TestEqual(TEXT("New login receives only its own chat"),Snapshot->GetArrayField(TEXT("chat_events")).Num(),1);
    if(!Snapshot->GetArrayField(TEXT("chat_events")).IsEmpty())TestEqual(TEXT("New login chat preserved"),Snapshot->GetArrayField(TEXT("chat_events"))[0]->AsObject()->GetStringField(TEXT("raw_text")),FString(TEXT("New login quest")));
    const FString TrackerId=P->Id;const uint64 DeliveredCursor=P->ChatCursor;
    H->Discover();P=H->Find(TrackerId);
    TestTrue(TEXT("Refresh preserves the delivered chat cursor"),P&&P->ChatCursor==DeliveredCursor);
    if(P)
    {
        TestTrue(TEXT("Refreshed tracker starts"),H->Start(P->Id));
        TestTrue(TEXT("Refresh does not replay previously delivered login chat"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).IsEmpty());
        C->OnChatMessage.Broadcast(TEXT("After refresh"),TEXT(""),ACEChatMessageType::System);
        TestEqual(TEXT("Refreshed tracker receives new chat immediately"),H->CompanionSnapshot(*P)->GetArrayField(TEXT("chat_events")).Num(),1);
    }
    return true;
}
#endif
