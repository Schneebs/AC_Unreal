#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "ACEClientSubsystem.h"
#include "ACEClientChatCommands.h"
#include "ACELoginSettings.h"
#include "ACESession.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginQuests.h"

// Explicit opt-in only (-ACELiveCompanion): logs the selected encrypted profile's
// character into the world in a running game (-game, works under -nullrhi) and checks
// that an installed companion plugin takes its declared roles through the generic plugin
// API: chat alias, quest_tracker, global_variables and mini_window, with no Lua errors.
//   -ACELiveCompanionRoot=<dir>   plugin storage root holding Installed/<plugin>
//   -ACELiveCompanionId=<id>      plugin id (default utilitybelt)
//   -ACELiveCompanionAlias=<name> expected chat alias (default ub)
//   -ACELiveCharacter=<name>      character to enter; without it the roster is listed
//   -ACELiveLoginProfile=<path>   encrypted login profile (default: this device's)
class FACELiveCompanionCheck : public IAutomationLatentCommand
{
public:
    FACELiveCompanionCheck(FAutomationTestBase* InTest,UGameInstance* InGame,FString InId,FString InAlias,FString InCharacter)
        : Test(InTest),Game(InGame),Id(MoveTemp(InId)),Alias(MoveTemp(InAlias)),Character(MoveTemp(InCharacter)),Started(FPlatformTime::Seconds()) {}
    virtual bool Update() override;
private:
    void CheckInWorld(UACEPluginSubsystem& Host);
    bool Finish(){if(auto* C=Game.IsValid()?Game->GetSubsystem<UACEClientSubsystem>():nullptr)C->Logout();return true;}
    FAutomationTestBase* Test;
    TWeakObjectPtr<UGameInstance> Game;
    FString Id,Alias,Character;
    double Started,InWorldAt=0,QuestsAskedAt=0;
    bool bRequestedEntry=false,bChecked=false;
};

bool FACELiveCompanionCheck::Update()
{
    const double Now=FPlatformTime::Seconds();
    auto* C=Game.IsValid()?Game->GetSubsystem<UACEClientSubsystem>():nullptr;
    auto* Host=Game.IsValid()?Game->GetSubsystem<UACEPluginSubsystem>():nullptr;
    if(!C||!Host){Test->AddError(TEXT("Game instance went away"));return true;}
    const auto State=C->GetSessionState();
    if(State==EACESessionState::Failed){Test->AddError(TEXT("Live connection failed"));return Finish();}
    if(!bRequestedEntry&&State==EACESessionState::CharacterSelect)
    {
        TArray<FString> Names;for(const auto& Entry:C->GetCharacters())if(Entry.DeleteSeconds==0)Names.Add(Entry.Name);
        Test->AddInfo(FString::Printf(TEXT("Roster on %s: %s"),*C->GetServerName(),*FString::Join(Names,TEXT(", "))));
        if(Character.IsEmpty()){Test->AddInfo(TEXT("No -ACELiveCharacter given; stopping at character selection."));return Finish();}
        bRequestedEntry=C->EnterWorldByName(Character);
        if(!Test->TestTrue(TEXT("World entry request accepted"),bRequestedEntry))return Finish();
        Started=Now;return false;
    }
    if(bRequestedEntry&&State==EACESessionState::InWorld)
    {
        if(InWorldAt==0)InWorldAt=Now;
        // Give the companion time to start and see its first snapshots.
        if(Now-InWorldAt<15)return false;
        if(!bChecked){bChecked=true;CheckInWorld(*Host);QuestsAskedAt=Now;return false;}
        // The quest provider answers by sending /myquests and publishing a quest_tracker patch.
        if(!ACEPluginQuests::Snapshot(Game.Get())&&Now-QuestsAskedAt<30)return false;
        Test->TestNotNull(TEXT("Quest provider published a quest_tracker patch after myquests"),ACEPluginQuests::Snapshot(Game.Get()).Get());
        if(const auto P=Host->Find(Id))
        {
            Test->TestTrue(TEXT("Companion still running at the end"),P->Running);
            int32 Errors=0;
            for(const auto& V:P->LogEntries)
            {
                const auto E=V->AsObject();FString Level,Text;
                if(E&&E->TryGetStringField(TEXT("level"),Level)&&Level==TEXT("error")){E->TryGetStringField(TEXT("text"),Text);Test->AddWarning(TEXT("Plugin log error: ")+Text);++Errors;}
            }
            Test->AddInfo(FString::Printf(TEXT("Plugin log: %d entries, %d errors; companion error: '%s'"),P->LogEntries.Num(),Errors,*P->CompanionError));
            Test->TestTrue(TEXT("No companion error"),P->CompanionError.IsEmpty());
        }
        return Finish();
    }
    if(Now-Started<60)return false;
    Test->AddError(bRequestedEntry?TEXT("Timed out entering the world"):TEXT("Timed out reaching character selection"));
    return Finish();
}

void FACELiveCompanionCheck::CheckInWorld(UACEPluginSubsystem& Host)
{
    const auto P=Host.Find(Id);
    if(!Test->TestNotNull(TEXT("Companion plugin discovered"),P.Get()))return;
    Test->TestTrue(TEXT("Companion is a companion"),P->Companion);
    Test->TestTrue(TEXT("Companion enabled"),P->Enabled);
    Test->TestTrue(TEXT("Companion running in world"),P->Running);
    Test->AddInfo(TEXT("Provides: ")+FString::Join(P->Provides,TEXT(","))+TEXT("; chat alias: ")+P->ChatAlias);
    for(const TCHAR* Role:{TEXT("quest_tracker"),TEXT("global_variables"),TEXT("mini_window")})
    {
        const auto Provider=Host.FindProvider(Role);
        Test->TestTrue(FString::Printf(TEXT("%s is provided by %s"),Role,*Id),Provider.Get()==P.Get());
    }
    Test->TestEqual(TEXT("Chat alias resolves to the companion"),ACEClientChatCommands::AliasedPlugin(Alias),Id);
    Test->TestEqual(TEXT("Typed alias line routes to the plugin command"),
        ACEClientChatCommands::CanonicalLine(TEXT("/")+Alias+TEXT(" help")),TEXT("/acueplugin ")+Id+TEXT(" help"));
    Test->TestTrue(TEXT("Plugin accepts a typed command"),Host.RunPluginCommand(Id+TEXT(" help")));
    ACEPluginQuests::Reset(Game.Get());
    Test->TestTrue(TEXT("Plugin accepts myquests"),Host.RunPluginCommand(Id+TEXT(" myquests")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACELiveCompanionTest,"ACE.Network.LiveCompanion",
    EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACELiveCompanionTest::RunTest(const FString&)
{
    if(!FParse::Param(FCommandLine::Get(),TEXT("ACELiveCompanion")))
    {AddInfo(TEXT("Skipped live companion check (requires explicit -ACELiveCompanion)."));return true;}
    UGameInstance* Game=nullptr;
    for(const auto& Context:GEngine->GetWorldContexts())
        if(Context.WorldType==EWorldType::Game&&Context.OwningGameInstance){Game=Context.OwningGameInstance;break;}
    if(!TestNotNull(TEXT("Running game instance (launch with -game)"),Game))return false;
    auto* C=Game->GetSubsystem<UACEClientSubsystem>();auto* Host=Game->GetSubsystem<UACEPluginSubsystem>();
    if(!TestNotNull(TEXT("Client subsystem"),C)||!TestNotNull(TEXT("Plugin subsystem"),Host))return false;

    FString Id=TEXT("utilitybelt"),Alias=TEXT("ub"),Character,Root;
    FParse::Value(FCommandLine::Get(),TEXT("ACELiveCompanionId="),Id);
    FParse::Value(FCommandLine::Get(),TEXT("ACELiveCompanionAlias="),Alias);
    FParse::Value(FCommandLine::Get(),TEXT("ACELiveCharacter="),Character);
    if(FParse::Value(FCommandLine::Get(),TEXT("ACELiveCompanionRoot="),Root))
    {
        // A separate storage root keeps the player's own plugin settings untouched.
        Host->StorageRoot=Root;Host->Settings=MakeShared<FJsonObject>();
        Host->Discover();
    }
    if(!Host->Find(Id)){AddError(TEXT("Companion not installed under the plugin root; discovery notice: ")+Host->Notice);return false;}
    if(!Host->Find(Id)->Enabled)Host->SetEnabled(Id,true);

    FACELoginSettings Profile;
    FString ProfilePath=ACELoginSettings::GetPath();
    FParse::Value(FCommandLine::Get(),TEXT("ACELiveLoginProfile="),ProfilePath);
    if(!TestTrue(TEXT("Encrypted local login profile loads"),ACELoginSettings::Load(Profile,ProfilePath)))return false;
    const auto* Server=Profile.SelectedServer();
    const auto* Account=Profile.Accounts.FindByPredicate([&](const auto& A){return A.Id==Profile.SelectedAccountId;});
    if(!TestNotNull(TEXT("Selected saved server"),Server)||!TestNotNull(TEXT("Selected saved account"),Account))return false;
    FString ExpectedServer;
    if(FParse::Value(FCommandLine::Get(),TEXT("ACELiveServer="),ExpectedServer)&&
        !TestTrue(TEXT("Selected profile targets requested server"),Server->Name.Equals(ExpectedServer,ESearchCase::IgnoreCase)))return false;
    if(!TestTrue(TEXT("Open live connection"),C->Login(Server->Host,Server->Port,Account->Username,Account->Password,Server->bGDLE)))return false;
    ADD_LATENT_AUTOMATION_COMMAND(FACELiveCompanionCheck(this,Game,Id,Alias,Character));
    return true;
}
#endif
