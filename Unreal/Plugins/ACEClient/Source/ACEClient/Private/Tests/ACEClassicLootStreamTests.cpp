#if WITH_DEV_AUTOMATION_TESTS
#include "Mods/ACEClassicLootStream.h"
#include "Mods/ACEClassicLootIndex.h"
#include "Mods/ACEPluginVM.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClassicLootStreamTest,"ACE.Plugins.ClassicLootStream",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEClassicLootStreamTest::RunTest(const FString&)
{
    const FString File=FPaths::CreateTempFilename(*FPaths::ProjectSavedDir(),TEXT("StreamLoot"),TEXT(".utl"));
    ON_SCOPE_EXIT{IFileManager::Get().Delete(*File);};
    FString Source=TEXT("UTL\r\n1\r\n67\r\n");
    for(int32 I=0;I<67;++I)
    {
        const FString Label=FString::Printf(TEXT("Row %d"),I);
        Source+=Label+TEXT("\r\nexpr\r\n2;10;12;9999\r\n-20\r\n9\r\n10\r\n123\r\n6\r\nTrue\r\n");
    }
    Source+=TEXT("SalvageCombine\r\n15\r\n1\r\n1-10\r\n0\r\n0\r\n");
    if(!FFileHelper::SaveStringToFile(Source,*File,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))return false;
    FString Error;auto Reader=ACEClassicLootStream::FReader::Open(File,Error);
    if(!TestTrue(TEXT("Open reads version and count"),Reader.IsValid()))return false;
    TestEqual(TEXT("All declared rules retained"),Reader->GetRuleCount(),67);
    TestFalse(TEXT("Cannot seek an unindexed page"),Reader->SeekPage(1,Error));
    ACEClassicLootStream::FRule Rule;
    for(int32 I=0;I<67;++I)
    {
        if(!TestTrue(TEXT("Read one complete rule"),Reader->ReadRule(Rule,Error)))return false;
        TestEqual(TEXT("First-match file order retained"),Rule.Ordinal,I);
    }
    TestTrue(TEXT("Signed counts, disabled and expression preserved"),Rule.KeepCount.IsSet()&&Rule.KeepCount.GetValue()==-20&&Rule.Disabled&&Rule.Expression==TEXT("expr")&&Rule.Priority==2&&Rule.Action==10);
    TestTrue(TEXT("Type/body order preserved"),Rule.Requirements.Num()==2&&Rule.Requirements[0].Type==12&&Rule.Requirements[0].Body==TEXT("10\r\n123\r\n"));
    TArray<TPair<FString,FString>> Sections;
    TestTrue(TEXT("Read intact named policy trailer"),Reader->ReadTrailer(Sections,Error)&&Sections.Num()==1&&Sections[0].Value==TEXT("1\r\n1-10\r\n0\r\n0\r\n"));
    TestTrue(TEXT("Reopen indexed middle page"),Reader->SeekPage(1,Error)&&Reader->ReadRule(Rule,Error)&&Rule.Ordinal==32&&Rule.Label==TEXT("Row 32"));
    TestTrue(TEXT("Return to first page without loading all rows"),Reader->SeekPage(0,Error)&&Reader->ReadRule(Rule,Error)&&Rule.Ordinal==0);
    auto Index=ACEClassicLootStream::FRuntimeIndex::Load(File,Error);
    if(!TestTrue(TEXT("Compact index loads all pages and trailer"),Index.IsValid()))return false;
    TestTrue(TEXT("Intern identical typed requirements without dropping any rule references"),Index->Rules.Num()==67&&Index->Conditions.Num()==2&&Index->References.Num()==134);
    for(int32 I=0;I<Index->Rules.Num();++I)
    {
        const auto& Entry=Index->Rules[I];
        if(!TestTrue(TEXT("Indexed rule and reference order, signed Keep, disabled preserved"),
            Entry.Label==FString::Printf(TEXT("Row %d"),I)&&Entry.FirstCondition==I*2&&Entry.ConditionCount==2
            &&Entry.KeepCount.IsSet()&&Entry.KeepCount.GetValue()==-20&&Entry.Disabled
            &&Index->References[Entry.FirstCondition]==0&&Index->References[Entry.FirstCondition+1]==1))return false;
    }
    TArray<FString> DirectIssues;
    auto DirectDocument=ACEVTProfile::Read(Source,TEXT("utl"),Error);
    if(!TestTrue(TEXT("Bounded classic reader accepts the same synthetic file"),DirectDocument.IsValid()))return false;
    auto Direct=ACEVTProfile::Convert(DirectDocument,DirectIssues);
    auto IndexedRule=Index->ConvertRule(32,DirectIssues);
    if(!TestTrue(TEXT("Index converts selected ordinal"),Direct&&IndexedRule&&DirectIssues.IsEmpty()))return false;
    const auto DirectRow=Direct->GetArrayField(TEXT("loot_rules"))[32]->AsObject();
    TestTrue(TEXT("Disabled row preserves ordinary import action and signed quota"),
        !IndexedRule->GetBoolField(TEXT("enabled")) && IndexedRule->GetStringField(TEXT("action"))==DirectRow->GetStringField(TEXT("action"))
        && IndexedRule->GetNumberField(TEXT("keep_up_to"))==DirectRow->GetNumberField(TEXT("keep_up_to")));
    Index->Rules[32].ConditionCount=ACEVTProfile::MaxLootConditions+2;
    auto OverLimit=Index->ConvertRule(32,DirectIssues);
    TestTrue(TEXT("Disabled over-limit row is inert"),OverLimit && !OverLimit->GetBoolField(TEXT("enabled")) && DirectIssues.IsEmpty());
    Index->Rules[32].ConditionCount=2;
    TestFalse(TEXT("Invalid ordinal fails and reports a diagnostic"),Index->ConvertRule(67,DirectIssues).IsValid());
    TestFalse(TEXT("Invalid ordinal provides reason"),DirectIssues.IsEmpty());
    DirectIssues.Reset();
    auto Profile=MakeShared<FJsonObject>();
    TestTrue(TEXT("File-level salvage is independent of individual pages"),Index->ApplySalvagePolicy(*Profile,DirectIssues)&&Profile->HasField(TEXT("salvage_policy")));
    Index->Trailer[0].Value=TEXT("bad");
    TestTrue(TEXT("Malformed policy keeps prior profile intact"),!Index->ApplySalvagePolicy(*Profile,DirectIssues)&&Profile->HasField(TEXT("salvage_policy")));
    Index->Trailer.Reset();DirectIssues.Reset();
    TestTrue(TEXT("No trailer clears stale file-level salvage"),Index->ApplySalvagePolicy(*Profile,DirectIssues)&&!Profile->HasField(TEXT("salvage_policy")));
    auto SharedIndex=MakeShared<ACEClassicLootStream::FRuntimeIndex>(MoveTemp(*Index));
    FACEPluginVM VM;VM.SetClassicLootIndex(TEXT("test"),SharedIndex);
    const FString Script=TEXT("return function(s) local r=classiclootrule(s.id,s.row); return {label=r.label,keep=r.keep_up_to,enabled=r.enabled} end");
    if(!TestTrue(TEXT("Load executor against staged index"),VM.Load(Script,Error)))return false;
    auto Snap=MakeShared<FJsonObject>();Snap->SetStringField(TEXT("id"),TEXT("test"));Snap->SetNumberField(TEXT("row"),33);
    TSharedPtr<FJsonObject> Intent;
    if(!TestTrue(TEXT("Engine Lua VM reads the exact indexed ordinal"),VM.Step(Snap,Profile,Intent,Error)))return false;
    TestTrue(TEXT("VM returns original label and behavior"),Intent->GetStringField(TEXT("label"))==TEXT("Row 32")&&Intent->GetNumberField(TEXT("keep"))==-20&&!Intent->GetBoolField(TEXT("enabled")));
    Snap->SetNumberField(TEXT("row"),0);
    TestFalse(TEXT("Lua VM refuses zero ordinal"),VM.Step(Snap,Profile,Intent,Error));
    Snap->SetNumberField(TEXT("row"),68);
    TestFalse(TEXT("Lua VM refuses one beyond end"),VM.Step(Snap,Profile,Intent,Error));
    Snap->SetNumberField(TEXT("row"),1);Snap->SetStringField(TEXT("id"),TEXT("different"));
    TestFalse(TEXT("Lua VM refuses other profile identity"),VM.Step(Snap,Profile,Intent,Error));
    const FString Folder=FPaths::GetPath(File),Filename=FPaths::GetCleanFilename(File);
    Profile->SetArrayField(TEXT("loot_rules"),{});
    TestFalse(TEXT("Invalid filename cannot escape managed loot folder"),VM.ActivateClassicLoot(Folder,TEXT("../")+Filename,*Profile,Error));
    TestTrue(TEXT("Rejected activation preserves prior rules"),Profile->HasField(TEXT("loot_rules"))&&!Profile->HasField(TEXT("classic_profile_id")));
    if(!TestTrue(TEXT("Activate a verified local file"),VM.ActivateClassicLoot(Folder,Filename,*Profile,Error)))return false;
    const FString ActiveId=Profile->GetStringField(TEXT("classic_profile_id"));
    TestTrue(TEXT("Activation selects the complete stream with fresh session id"),!ActiveId.IsEmpty()&&Profile->GetNumberField(TEXT("classic_rule_count"))==67&&!Profile->HasField(TEXT("loot_rules"))&&Profile->HasField(TEXT("salvage_policy")));
    Snap->SetStringField(TEXT("id"),ActiveId);Snap->SetNumberField(TEXT("row"),67);
    TestTrue(TEXT("Activated VM resolves final rule"),VM.Step(Snap,Profile,Intent,Error)&&Intent->GetStringField(TEXT("label"))==TEXT("Row 66"));
    FJsonObject Persisted;Persisted.SetStringField(TEXT("loot_classic_filename"),Filename);Persisted.SetArrayField(TEXT("loot_rules"),{});
    FJsonObject Tick;Tick.Values=Persisted.Values;
    if(!TestTrue(TEXT("Activate from persisted filename in ephemeral tick profile"),VM.PrepareClassicLoot(Folder,Tick,Error)))return false;
    const FString FirstId=Tick.GetStringField(TEXT("classic_profile_id"));
    TestTrue(TEXT("Persisted profile retains normal rules and has no per-session id"),Persisted.HasField(TEXT("loot_rules"))&&!Persisted.HasField(TEXT("classic_profile_id")));
    Tick.Values=Persisted.Values;
    TestTrue(TEXT("Same selection reuses activation"),VM.PrepareClassicLoot(Folder,Tick,Error)&&Tick.GetStringField(TEXT("classic_profile_id"))==FirstId);
    FJsonObject Normal;Normal.SetArrayField(TEXT("loot_rules"),{});
    TestTrue(TEXT("Switching back to normal profile leaves regular rules intact"),VM.PrepareClassicLoot(Folder,Normal,Error)&&Normal.HasField(TEXT("loot_rules"))&&!Normal.HasField(TEXT("classic_profile_id")));
    Snap->SetStringField(TEXT("id"),FirstId);
    TestFalse(TEXT("Previous active id cannot resolve after regular profile switch"),VM.Step(Snap,Profile,Intent,Error));
    Tick.Values=Persisted.Values;
    TestTrue(TEXT("Reload binds a new session id"),VM.PrepareClassicLoot(Folder,Tick,Error)&&Tick.GetStringField(TEXT("classic_profile_id"))!=FirstId);
    const FString PriorId=Tick.GetStringField(TEXT("classic_profile_id"));
    const FString BadPath=FPaths::CreateTempFilename(*Folder,TEXT("UnsupportedLoot"),TEXT(".utl"));
    ON_SCOPE_EXIT{IFileManager::Get().Delete(*BadPath);};
    FString BadSource=Source.Replace(TEXT("1\r\n67\r\n"),TEXT("1\r\n68\r\n"));
    BadSource=BadSource.Replace(TEXT("SalvageCombine\r\n"),TEXT("Unsupported last rule\r\n\r\n0;1;9998\r\n3\r\nx\r\nSalvageCombine\r\n"));
    if(!FFileHelper::SaveStringToFile(BadSource,*BadPath,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))return false;
    FJsonObject BadTick;BadTick.SetStringField(TEXT("loot_classic_filename"),FPaths::GetCleanFilename(BadPath));
    TestFalse(TEXT("Late unsupported condition refuses entire file"),VM.PrepareClassicLoot(Folder,BadTick,Error));
    TestTrue(TEXT("Runtime preflight identifies final invalid rule"),Error.Contains(TEXT("Rule 68"))&&Error.Contains(TEXT("Unsupported last rule")));
    Snap->SetStringField(TEXT("id"),PriorId);Snap->SetNumberField(TEXT("row"),67);
    TestTrue(TEXT("Failed activation preserves previous working selection"),VM.Step(Snap,Profile,Intent,Error)&&Intent->GetStringField(TEXT("label"))==TEXT("Row 66"));
    const FString SalvagePath=FPaths::CreateTempFilename(*Folder,TEXT("SalvagePresence"),TEXT(".utl"));
    ON_SCOPE_EXIT{IFileManager::Get().Delete(*SalvagePath);};
    FJsonObject SalvageProfile;
    const FString DisabledSalvage=TEXT("UTL\r\n1\r\n1\r\nRecycled Armor\r\n\r\n0;2;9999\r\n6\r\nTrue\r\n");
    if(!FFileHelper::SaveStringToFile(DisabledSalvage,*SalvagePath,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))return false;
    if(!TestTrue(TEXT("Disabled salvage profile activates"),VM.ActivateClassicLoot(Folder,FPaths::GetCleanFilename(SalvagePath),SalvageProfile,Error)))return false;
    TestFalse(TEXT("Disabled salvage rule does not initiate inventory scans"),SalvageProfile.GetBoolField(TEXT("classic_has_salvage")));
    const FString EnabledSalvage=DisabledSalvage.Replace(TEXT("6\r\nTrue"),TEXT("7\r\nFalse"));
    if(!FFileHelper::SaveStringToFile(EnabledSalvage,*SalvagePath,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))return false;
    if(!TestTrue(TEXT("Enabled salvage profile activates"),VM.ActivateClassicLoot(Folder,FPaths::GetCleanFilename(SalvagePath),SalvageProfile,Error)))return false;
    TestTrue(TEXT("Enabled salvage rule permits inventory scans"),SalvageProfile.GetBoolField(TEXT("classic_has_salvage")));
    Reader.Reset();
    FFileHelper::SaveStringToFile(TEXT("UTL\n1\n1\nBad\n\n0;1;12\n8\nshort"),*File);
    Reader=ACEClassicLootStream::FReader::Open(File,Error);
    TestTrue(TEXT("Malformed rule is diagnosed at exact ordinal and byte"),Reader&&!Reader->ReadRule(Rule,Error)&&Error.Contains(TEXT("rule 1 at byte")));
    return !HasAnyErrors();
}

// Run one file per test so native automation can emit progress between large profiles.
IMPLEMENT_COMPLEX_AUTOMATION_TEST(FACEClassicLootCorpusTest,"ACE.Plugins.ClassicLootCorpus",EAutomationTestFlags::ClientContext|EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
void FACEClassicLootCorpusTest::GetTests(TArray<FString>& Names,TArray<FString>& Commands) const
{
    FString Folder;
    if(!FParse::Value(FCommandLine::Get(),TEXT("ClassicLootCorpus="),Folder))return;
    TArray<FString> Files;
    IFileManager::Get().FindFiles(Files,*(Folder/TEXT("GradeLoot*.utl")),true,false);
    Files.Sort();
    int32 Count=0;
    for(const FString& Filename:Files)
    {
        const FString Path=Folder/Filename;
        if(IFileManager::Get().FileSize(*Path)<=4*1024*1024)continue;
        Names.Add(FPaths::GetBaseFilename(Filename));
        Commands.Add(Path);
        ++Count;
    }
    Names.Add(TEXT("InstalledFileCount"));
    Commands.Add(FString::Printf(TEXT("count=%d"),Count));
}
bool FACEClassicLootCorpusTest::RunTest(const FString& Path)
{
    if(Path.StartsWith(TEXT("count=")))return TestEqual(TEXT("All installed oversized GradeLoot profiles were discovered"),FCString::Atoi(*Path.Mid(6)),42);
    FString Error;
    auto Index=ACEClassicLootStream::FRuntimeIndex::Load(Path,Error);
    if(!Index){AddError(Path+TEXT(": unable to load: ")+Error);return false;}
    if(!Index->ValidateForRuntime(Error)){AddError(Path+TEXT(": runtime preflight: ")+Error);return false;}
    TArray<FString> Issues;
    FJsonObject Profile;
    if(!Index->ApplySalvagePolicy(Profile,Issues)){AddError(Path+TEXT(": salvage policy: ")+FString::Join(Issues,TEXT("; ")));return false;}
    const int32 Count=Index->Rules.Num();
    if(!TestTrue(*Path,Count>0))return false;
    for(const int32 I:{0,Count/2,Count-1})
    {
        auto Rule=Index->ConvertRule(I,Issues);
        if(!Rule || !Issues.IsEmpty()){AddError(FString::Printf(TEXT("%s: rule %d/%d: %s"),*Path,I+1,Count,*FString::Join(Issues,TEXT("; "))));return false;}
        TestEqual(*FString::Printf(TEXT("%s ordinal %d preserves file label"),*Path,I+1),Rule->GetStringField(TEXT("label")),Index->Rules[I].Label);
        TestEqual(*FString::Printf(TEXT("%s ordinal %d preserves enabled flag"),*Path,I+1),Rule->GetBoolField(TEXT("enabled")),!Index->Rules[I].Disabled);
    }
    AddInfo(FString::Printf(TEXT("%s validated: %d rules, %d pooled conditions, %d references; checked rules %d, %d, %d; %d trailer sections"),*Path,Count,Index->Conditions.Num(),Index->References.Num(),1,Count/2+1,Count,Index->Trailer.Num()));
    return !HasAnyErrors();
}

#endif
