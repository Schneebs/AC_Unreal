#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Serialization/JsonSerializer.h"
#include "Mods/ACEVTProfile.h"
#include "Mods/ACEVTRegex.h"
#include "Mods/ACEVTObjectClass.h"
#include "Mods/ACEPluginLandscape.h"
#include "Mods/ACEPluginVM.h"
namespace
{
TSharedPtr<FJsonObject> AdapterJSON(const TCHAR* Text){TSharedPtr<FJsonObject> O;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O);return O;}
FString CommandMetaFile(const FString& Command)
{return TEXT("1\nCondAct\n5\nCType\nAType\nCData\nAData\nState\nn\nn\nn\nn\nn\n1\ni\n1\ni\n2\ni\n0\ns\n")+Command+TEXT("\ns\nDefault\n");}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTAdaptersTest,"ACE.Plugins.LegacyAdapters",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTAdaptersTest::RunTest(const FString&)
{
    FString Error,Script;TArray<FString> Issues;TSharedPtr<FJsonObject> Intent;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    {
        TArray<FString> Problems;auto Command=ACEVTProfile::CompileCommand(TEXT("/vt opt set CombineSalvage true"),Problems);
        TestEqual(TEXT("VT's actual CombineSalvage option has an adapter"),Problems.Num(),0);
        TestEqual(TEXT("CombineSalvage controls bag combining"),Command->GetStringField(TEXT("key")),FString(TEXT("salvage_combine")));
        TestTrue(TEXT("CombineSalvage retains the requested state"),Command->GetBoolField(TEXT("value")));
        for(const auto& Pair:TMap<FString,FString>{{TEXT("PeaceModeWhenIdle"),TEXT("idle_peace")},{TEXT("BoostLootPriority"),TEXT("loot_priority")}})
        {
            TArray<FString> AliasIssues;
            auto Toggle=ACEVTProfile::CompileCommand(TEXT("/ucm opt set ")+Pair.Key+TEXT(" false"),AliasIssues);
            if(!TestTrue(TEXT("Imported profile option spelling compiles"),Toggle.IsValid()&&AliasIssues.IsEmpty()))return false;
            TestEqual(*Pair.Key,Toggle->GetStringField(TEXT("key")),Pair.Value);
            TestFalse(TEXT("Explicit false is retained"),Toggle->GetBoolField(TEXT("value")));
        }
    }
    {
        auto S=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"stamina":100,"max_stamina":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"char_strings":{"1":"Alice"},"fellowship":{"members":[{"id":2,"name":"Bob","share_loot":true}]},"corpses":[{"id":10,"name":"Corpse","distance":2,"identified":true,"ownership_available":true,"observed_age":10,"killer":"Alice","rare":false}]})"));
        auto P=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"loot_rules":[{"action":"keep"}]})"));
        auto Corpse=S->GetArrayField(TEXT("corpses"))[0]->AsObject();
        auto Opens=[&](){FACEPluginVM V;V.Load(Script,Error);TestTrue(TEXT("Corpse policy executes"),V.Step(S,P,Intent,Error));FString Action;return Intent&&Intent->TryGetStringField(TEXT("action"),Action)&&Action==TEXT("open_corpse");};
        TestTrue(TEXT("Own corpse opens"),Opens());
        S->GetObjectField(TEXT("char_strings"))->SetStringField(TEXT("1"),TEXT("+Alice"));
        Corpse->SetStringField(TEXT("killer"),TEXT("alice"));TestTrue(TEXT("Administrator prefix and name case do not exclude own kills"),Opens());
        Corpse->SetStringField(TEXT("killer"),TEXT("Alicia"));TestFalse(TEXT("Similar names do not grant ownership"),Opens());
        Corpse->SetStringField(TEXT("killer"),TEXT("Bob"));TestFalse(TEXT("Fellow loot requires enabled setting"),Opens());
        P->SetBoolField(TEXT("loot_fellow_corpses"),true);TestTrue(TEXT("Sharing fellow corpse opens immediately"),Opens());
        S->GetObjectField(TEXT("fellowship"))->GetArrayField(TEXT("members"))[0]->AsObject()->SetStringField(TEXT("name"),TEXT("+BOB"));
        TestTrue(TEXT("Sharing administrator fellow uses normalized ownership"),Opens());
        S->GetObjectField(TEXT("fellowship"))->GetArrayField(TEXT("members"))[0]->AsObject()->SetBoolField(TEXT("share_loot"),false);TestFalse(TEXT("Nonsharing fellow remains reserved"),Opens());
        Corpse->SetNumberField(TEXT("observed_age"),100);TestTrue(TEXT("Fellow reservation expires at 100 seconds"),Opens());
        Corpse->SetStringField(TEXT("killer"),TEXT("Stranger"));TestFalse(TEXT("Other corpses require all-corpses option"),Opens());P->SetBoolField(TEXT("loot_all_corpses"),true);TestTrue(TEXT("Unreserved stranger corpse opens"),Opens());
        Corpse->SetNumberField(TEXT("observed_age"),99);TestFalse(TEXT("All-corpses does not ignore reservation"),Opens());
        Corpse->SetNumberField(TEXT("observed_age"),200);Corpse->SetBoolField(TEXT("rare"),true);TestFalse(TEXT("Other player's rare stays excluded"),Opens());
        auto Candidates=AdapterJSON(TEXT(R"({"corpses":[
            {"id":11,"name":"Pending","distance":1,"ownership_available":true},
            {"id":12,"name":"Normal","distance":2,"identified":true,"ownership_available":true,"killer":"Alice"},
            {"id":13,"name":"Reserved","distance":3,"identified":true,"ownership_available":true,"killer":"Bob","rare":true,"observed_age":120},
            {"id":14,"name":"Rare","distance":7,"identified":true,"ownership_available":true,"killer":"Alice","rare":true},
            {"id":15,"name":"Near rare","distance":5,"identified":true,"ownership_available":true,"killer":"Alice","rare":true}
        ]})"));
        const auto& Rows=Candidates->GetArrayField(TEXT("corpses"));
        S->SetArrayField(TEXT("corpses"),Rows);
        TestTrue(TEXT("Nearest eligible rare outranks closer ordinary, reserved and unassessed corpses"),Opens()&&Intent->GetNumberField(TEXT("item"))==15);
        Rows[4]->AsObject()->SetBoolField(TEXT("line_of_sight"),false);
        TestTrue(TEXT("Rare priority respects sight"),Opens()&&Intent->GetNumberField(TEXT("item"))==14);
        P->SetNumberField(TEXT("loot_range"),6);
        TestTrue(TEXT("Out of range rare does not prevent ordinary pickup"),Opens()&&Intent->GetNumberField(TEXT("item"))==12);
        P->SetBoolField(TEXT("loot_only_rare"),true);
        TestTrue(TEXT("Remaining unknown corpse is assessed before ownership is assumed"),!Opens()&&Intent&&Intent->GetStringField(TEXT("action"))==TEXT("identify")&&Intent->GetNumberField(TEXT("item"))==11);
    }
    for(const FString Args:{TEXT("start"),TEXT("stop"),TEXT("jump 90 true 600 strafeleft"),TEXT("tapjump"),TEXT("forcebuff"),TEXT("cancelforcebuff"),TEXT("echo Some message"),TEXT("setmetastate Test state"),TEXT("mexec 1+2"),TEXT("opt set AttackDistance 0.2"),TEXT("enablecombat true"),TEXT("enablebuffing false"),TEXT("enablenav true"),TEXT("enablelooting false"),TEXT("nav load Walk home"),TEXT("meta load Example"),TEXT("loot load Rings"),TEXT("looting load Rings"),TEXT("settings load Mage")})
    {
        TArray<FString> OldIssues,NewIssues;auto Old=ACEVTProfile::CompileCommand(TEXT("/vt ")+Args,OldIssues);auto New=ACEVTProfile::CompileCommand(TEXT("/acueucm ")+Args,NewIssues);
        TestEqual(*(Args+TEXT(" legacy accepted")),OldIssues.Num(),0);TestEqual(*(Args+TEXT(" native accepted")),NewIssues.Num(),0);
        FString OldJson,NewJson;FJsonSerializer::Serialize(Old.ToSharedRef(),TJsonWriterFactory<>::Create(&OldJson));FJsonSerializer::Serialize(New.ToSharedRef(),TJsonWriterFactory<>::Create(&NewJson));
        TestEqual(*(Args+TEXT(" identical native instruction")),OldJson,NewJson);
        TestTrue(TEXT("Converted command uses client namespace"),Old->GetStringField(TEXT("source_command")).StartsWith(TEXT("/acueucm ")));
        TArray<FString> AliasIssues;auto Alias=ACEVTProfile::CompileCommand(TEXT("/ucm ")+Args,AliasIssues);FString AliasJson;
        FJsonSerializer::Serialize(Alias.ToSharedRef(),TJsonWriterFactory<>::Create(&AliasJson));
        TestEqual(*(Args+TEXT(" old UCM alias accepted")),AliasIssues.Num(),0);
        TestEqual(*(Args+TEXT(" old UCM alias keeps behavior")),AliasJson,NewJson);
    }
    TestEqual(TEXT("Prefix lookalike is not rewritten"),ACEVTProfile::NativeCommand(TEXT("/vtank jump")),FString(TEXT("/vtank jump")));
    TestEqual(TEXT("Case-insensitive command conversion"),ACEVTProfile::NativeCommand(TEXT(" /VT jump 90 false 1000 ")),FString(TEXT("/acueucm jump 90 false 1000")));
    TestEqual(TEXT("Native prefix lookalike is not rewritten"),ACEVTProfile::NativeCommand(TEXT("/acueucmfoo jump")),FString(TEXT("/acueucmfoo jump")));
    for(const auto& Spelling:TArray<FString>{TEXT("True"),TEXT("FALSE"),TEXT("tRuE"),TEXT("fAlSe")})
    {
        TArray<FString> Problems;
        auto Compiled=ACEVTProfile::CompileCommand(TEXT("/ucm mexec getvar[Completed]==")+Spelling,Problems);
        if(!TestTrue(TEXT("Mixed-case retail boolean expression compiles"),Compiled.IsValid()&&Problems.IsEmpty()))return false;
        auto Right=Compiled->GetObjectField(TEXT("expression"))->GetObjectField(TEXT("right"));
        bool Value=false;
        if(!TestTrue(TEXT("Boolean spelling retains boolean type"),Right->HasTypedField<EJson::Boolean>(TEXT("value"))&&Right->TryGetBoolField(TEXT("value"),Value)))return false;
        TestEqual(*Spelling,Value,Spelling.Equals(TEXT("true"),ESearchCase::IgnoreCase));
    }
    ACEVTRegex::FCaptures Captures;
    TestTrue(TEXT("Empty regex is a valid match-all filter"),ACEVTRegex::Match(TEXT(""),TEXT("A spell"),Captures,Error));
    TestTrue(TEXT("Named chat capture with escaped punctuation"),ACEVTRegex::Match(TEXT("^\\[Fellowship\\] (?<speaker>.+) says, \"!start\"$"),TEXT("[Fellowship] Test Player says, \"!start\""),Captures,Error));
    TestEqual(TEXT("Captured full sender"),Captures.FindRef(TEXT("speaker")),FString(TEXT("Test Player")));
    TestTrue(TEXT("Mixed named and unnamed captures"),ACEVTRegex::Match(TEXT("(?<name>A)(B)"),TEXT("AB"),Captures,Error));
    TestEqual(TEXT("Dotnet unnamed group numbered first"),Captures.FindRef(TEXT("1")),FString(TEXT("B")));
    TestEqual(TEXT("Dotnet named group numbered after unnamed"),Captures.FindRef(TEXT("2")),FString(TEXT("A")));
    TestTrue(TEXT("Dotnet apostrophe named captures translate"),ACEVTRegex::Match(TEXT("(?'speaker'A)(B)"),TEXT("AB"),Captures,Error));
    TestEqual(TEXT("Translated named capture preserves name"),Captures.FindRef(TEXT("speaker")),FString(TEXT("A")));
    TestTrue(TEXT("Fixed positive lookbehind"),ACEVTRegex::Match(TEXT("(?<=Prefix )(word)\\1"),TEXT("Prefix wordword"),Captures,Error));
    TestEqual(TEXT("Lookbehind does not add a capture"),Captures.FindRef(TEXT("1")),FString(TEXT("word")));
    TestTrue(TEXT("Negative lookbehind"),ACEVTRegex::Test(TEXT("(?<!No )Loot"),TEXT("Yes Loot"),Error));
    TestFalse(TEXT("Negative lookbehind rejects prohibited prefix"),ACEVTRegex::Test(TEXT("(?<!No )Loot"),TEXT("No Loot"),Error));
    TestTrue(TEXT("Comments cannot change named capture numbering"),ACEVTRegex::Match(TEXT("(?# ignored (?<fake)(?'word'A)(B)\\k'word'"),TEXT("ABA"),Captures,Error));
    TestEqual(TEXT("Named backreference retains .NET output numbering"),Captures.FindRef(TEXT("1")),FString(TEXT("B")));
    TestEqual(TEXT("Comment excluded from named captures"),Captures.FindRef(TEXT("word")),FString(TEXT("A")));
    TestFalse(TEXT("Unterminated comment rejected"),ACEVTRegex::Validate(TEXT("(?# broken"),Error));
    TestFalse(TEXT("Unbounded lookbehind remains explicit error"),ACEVTRegex::Validate(TEXT("(?<=a*)b"),Error));
    for(int I=0;I<600;++I)
    {
        const FString Pattern=FString::Printf(TEXT("^(?<value>Item%d)$"),I);
        TestTrue(TEXT("Bounded predicate cache matches changing text"),ACEVTRegex::Test(Pattern,FString::Printf(TEXT("Item%d"),I),Error));
    }
    TestTrue(TEXT("Evicted pattern recompiles with capture mapping intact"),ACEVTRegex::Match(TEXT("(?'speaker'A)(B)"),TEXT("AB"),Captures,Error));
    TestEqual(TEXT("Cached captures retain .NET numbering"),Captures.FindRef(TEXT("1")),FString(TEXT("B")));
    for(int I=0;I<2;++I)
    {
        TestFalse(TEXT("Predicate negative results stay negative"),ACEVTRegex::Test(TEXT("^Fire$"),TEXT("Cold"),Error));
        TestTrue(TEXT("No-match is not an error"),Error.IsEmpty());
        TestTrue(TEXT("Changing text cannot reuse another input's result"),ACEVTRegex::Test(TEXT("^Fire$"),TEXT("Fire"),Error));
        TestFalse(TEXT("Invalid predicates never become cached no-match results"),ACEVTRegex::Test(TEXT("["),TEXT("Fire"),Error));
        TestFalse(TEXT("Invalid pattern keeps its diagnostic"),Error.IsEmpty());
    }
    TestTrue(TEXT("Extended-mode comments excluded from parsing"),ACEVTRegex::Validate(TEXT("(?x)a # comment ("),Error));
    TestTrue(TEXT("Extended mode preserves escaped and class whitespace"),ACEVTRegex::Match(TEXT("(?x) ^ (?<word>A) # fake (?<ignore>\n (B) [ #] \\# $"),TEXT("AB #"),Captures,Error));
    TestEqual(TEXT("Extended mode keeps unnamed-first numbering"),Captures.FindRef(TEXT("1")),FString(TEXT("B")));
    TestEqual(TEXT("Extended mode keeps named capture"),Captures.FindRef(TEXT("word")),FString(TEXT("A")));
    TestTrue(TEXT("Scoped extended mode restores outer whitespace rules"),ACEVTRegex::Test(TEXT("^(?x:A B)(?-x: C )D$"),TEXT("AB C D"),Error));
    TestFalse(TEXT("Disabled extended mode whitespace is mandatory"),ACEVTRegex::Test(TEXT("^(?x:A B)(?-x: C )D$"),TEXT("ABCD"),Error));
    TestFalse(TEXT("Extended mode cannot repair invalid group names"),ACEVTRegex::Validate(TEXT("(?x)(?<na me>A)"),Error));
    TestFalse(TEXT("Extended mode cannot repair invalid group prefixes"),ACEVTRegex::Validate(TEXT("(?x)(? <name>A)"),Error));
    TestFalse(TEXT("Spaced braces are not converted into a quantifier"),ACEVTRegex::Test(TEXT("(?x)^a{1, 2}$"),TEXT("aa"),Error));
    TestTrue(TEXT("Spaced braces retain dotnet literal semantics"),ACEVTRegex::Test(TEXT("(?x)^a{1, 2}$"),TEXT("a{1,2}"),Error));
    TestTrue(TEXT("Unicode property escapes retain their braces"),ACEVTRegex::Test(TEXT("(?x)^\\p{Lu}\\P{Lu}$"),TEXT("Aa"),Error));
    TestTrue(TEXT("Dotnet four digit hex escape stays one character"),ACEVTRegex::Test(TEXT("^\\x1234\\u0041$"),FString::Chr(TCHAR(0x1234))+TEXT("A"),Error));
    TestFalse(TEXT("Extended whitespace cannot repair a malformed escape"),ACEVTRegex::Validate(TEXT("(?x)\\u00 41"),Error));
    TestTrue(TEXT("Mixed numeric and named backreferences remap"),ACEVTRegex::Match(TEXT("^(?<name>A)(B)\\1\\2$"),TEXT("ABBA"),Captures,Error));
    TestFalse(TEXT("ICU source-order references cannot leak through"),ACEVTRegex::Test(TEXT("^(?<name>A)(B)\\1\\2$"),TEXT("ABAB"),Error));
    TestTrue(TEXT("Delimited numeric reference remains separate from next digit"),ACEVTRegex::Test(TEXT("^(?<name>A)(B)\\k<1>2$"),TEXT("ABB2"),Error));
    TestTrue(TEXT("Explicit capture mode excludes ordinary groups"),ACEVTRegex::Match(TEXT("(?n)^(A)(?<word>B)(?-n:(C))\\1\\2$"),TEXT("ABCCB"),Captures,Error));
    TestEqual(TEXT("Explicit capture mode result numbering"),Captures.FindRef(TEXT("1")),FString(TEXT("C")));
    TestTrue(TEXT("Missing multidigit reference uses dotnet octal fallback"),ACEVTRegex::Test(TEXT("^(A)\\10$"),FString(TEXT("A"))+TCHAR(8),Error));
    TestFalse(TEXT("Undefined single-digit reference is rejected"),ACEVTRegex::Validate(TEXT("(?<name>A)\\2"),Error));
    TestTrue(TEXT("Balancing groups import with capture history"),ACEVTRegex::Validate(TEXT("(?<open>a)(?<-open>b)"),Error));
    TestTrue(TEXT("Conditional groups import with capture participation"),ACEVTRegex::Validate(TEXT("(a)?(?(1)b|c)"),Error));
    TestFalse(TEXT("Capture limit enforced on import"),ACEVTRegex::Validate(FString::ChrN(33,'(')+FString::ChrN(33,')'),Error));
    const double Start=FPlatformTime::Seconds();
    TestFalse(TEXT("Pathological regex cannot hang the game thread"),ACEVTRegex::Match(TEXT("(a+)+$"),FString::ChrN(4000,'a')+TEXT("!"),Captures,Error));
    TestTrue(TEXT("Match failure explains work limit"),!Error.IsEmpty());TestTrue(TEXT("Regex terminates within bounded wall time"),FPlatformTime::Seconds()-Start<.5);
    FACEWorldObject Object;Object.ItemType=ACEItemType::Creature;Object.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;
    TestEqual(TEXT("Monster Decal class is five, not mana-stone class"),ACEVTObjectClass::Classify(Object),5);
    Object.ObjectDescriptionFlags=0;TestEqual(TEXT("Non-attackable creature is NPC"),ACEVTObjectClass::Classify(Object),37);
    Object.ItemType=0;Object.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse;TestEqual(TEXT("Corpse class"),ACEVTObjectClass::Classify(Object),27);
    auto S=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[{"id":9,"name":"Quest Token","count":2}],"route_objects":[{"id":10,"name":"Collector","object_class":37,"distance":1}],"action_serial":0,"teleport_sequence":0})"));
    auto Compile=[&](const FString& Command){auto D=ACEVTProfile::Read(CommandMetaFile(Command),TEXT("met"),Error);auto P=ACEVTProfile::Convert(D,Issues);P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);P->SetStringField(TEXT("combat"),TEXT("off"));return P;};
    {
        auto Tell=Compile(TEXT("/t reawakener, xp"));
        TestEqual(TEXT("T10 XP tell imports"),Issues.Num(),0);
        FACEPluginVM TellVM;
        if(!TellVM.Load(Script,Error)||!TellVM.Step(S,Tell,Intent,Error)){AddError(Error);return false;}
        TestEqual(TEXT("Private tell intent has recipient"),Intent->GetStringField(TEXT("recipient")),FString(TEXT("reawakener")));
        TestEqual(TEXT("Private tell carries the XP request"),Intent->GetStringField(TEXT("text")),FString(TEXT("xp")));
        TArray<FString> ParseIssues;
        for(const auto* Reply:{TEXT("/r #proceeding"),TEXT("/rp #proceeding"),TEXT("/reply #proceeding")})
        {
            auto Cmd=ACEVTProfile::CompileCommand(Reply,ParseIssues);
            if(!TestTrue(TEXT("Imported reply alias compiles to addressed chat"),Cmd&&ParseIssues.IsEmpty()&&Cmd->GetBoolField(TEXT("reply"))&&Cmd->GetStringField(TEXT("text"))==TEXT("#proceeding")))return false;
        }
        auto Multi=ACEVTProfile::CompileCommand(TEXT("/tell \"Old Friend\", hello, again"),ParseIssues);
        TestEqual(TEXT("Quoted target is unwrapped"),Multi->GetStringField(TEXT("recipient")),FString(TEXT("Old Friend")));
        TestEqual(TEXT("Body preserves later commas"),Multi->GetStringField(TEXT("text")),FString(TEXT("hello, again")));
        ACEVTProfile::CompileCommand(TEXT("/t , xp"),ParseIssues);
        TestFalse(TEXT("Missing tell recipient is rejected"),ParseIssues.IsEmpty());
    }
    {
        auto Tap=Compile(TEXT("/mt send msg w"));
        TestEqual(TEXT("FreeRoam Mag-Tools W tap imports"),Issues.Num(),0);
        FACEPluginVM TapVM;
        if(!TapVM.Load(Script,Error)||!TapVM.Step(S,Tap,Intent,Error)){AddError(Error);return false;}
        TestEqual(TEXT("FreeRoam emits a single controller key tap"),Intent->GetStringField(TEXT("action")),FString(TEXT("tap_w")));
        TestFalse(TEXT("W tap has no chat payload"),Intent->HasField(TEXT("text")));
    }
    {
        auto Query=Compile(TEXT("/myquests"));
        TestEqual(TEXT("Retail quest refresh imports"),Issues.Num(),0);
        FACEPluginVM QueryVM;
        if(!QueryVM.Load(Script,Error)||!QueryVM.Step(S,Query,Intent,Error)){AddError(Error);return false;}
        TestEqual(TEXT("Quest refresh goes through server talk"),Intent->GetStringField(TEXT("action")),FString(TEXT("say")));
        TestEqual(TEXT("Quest request matches the retail command"),Intent->GetStringField(TEXT("text")),FString(TEXT("/myquests")));
        TestFalse(TEXT("Quest request has no private recipient"),Intent->HasField(TEXT("recipient")));
    }
    {
        auto Guild=Compile(TEXT("/a Timer not up for ApostateFinale"));
        TestEqual(TEXT("Allegiance timer notification imports"),Issues.Num(),0);
        FACEPluginVM GuildVM;
        if(!GuildVM.Load(Script,Error)||!GuildVM.Step(S,Guild,Intent,Error)){AddError(Error);return false;}
        TestEqual(TEXT("Keeps the private allegiance channel"),Intent->GetStringField(TEXT("action")),FString(TEXT("allegiance_chat")));
        TestEqual(TEXT("Keeps the original message text"),Intent->GetStringField(TEXT("text")),FString(TEXT("Timer not up for ApostateFinale")));
    }
    {
        TArray<FString> VendorIssues;
        auto Add=ACEVTProfile::CompileCommand(TEXT("/mt vendor addsell Letter From Mouf"),VendorIssues);
        auto Sell=ACEVTProfile::CompileCommand(TEXT("/mt vendor sell"),VendorIssues);
        if(!TestTrue(TEXT("SellLetterToMouf navigation commands import"),Add&&Sell&&VendorIssues.IsEmpty()))return false;
        TestEqual(TEXT("Named offer operation"),Add->GetStringField(TEXT("op")),FString(TEXT("vendor_offer_named")));
        TestEqual(TEXT("Retail letter name"),Add->GetStringField(TEXT("name")),FString(TEXT("Letter From Mouf")));
        TestFalse(TEXT("Addsell requires exact name"),Add->GetBoolField(TEXT("partial")));
        TestEqual(TEXT("Retail vendor checkout"),Sell->GetStringField(TEXT("op")),FString(TEXT("vendor_checkout")));
    }
    auto Give=Compile(TEXT("/mt give Quest Token to Collector"));TestEqual(TEXT("Give compiles"),Issues.Num(),0);FACEPluginVM VM;VM.Load(Script,Error);
    {
        // Manual commands run through the same executor without starting the
        // saved hunt, and their queue is consumed exactly once by the host.
        auto Chat=AdapterJSON(TEXT(R"({"combat":"auto","buffing":true,"navigation":true,"ucm_command_only":true})"));
        Chat->SetArrayField(TEXT("ucm_commands"),{MakeShared<FJsonValueObject>(ACEVTProfile::CompileCommand(TEXT("/ucm jump 90 true 600 strafeleft"),Issues))});
        FACEPluginVM Manual;Manual.Load(Script,Error);TestTrue(TEXT("Manual UCM jump executes"),Manual.Step(S,Chat,Intent,Error));
        if(Intent){TestEqual(TEXT("Manual jump action"),Intent->GetStringField(TEXT("action")),FString(TEXT("jump")));TestEqual(TEXT("Manual heading matches imported jump"),Intent->GetNumberField(TEXT("heading")),180.);}
        Chat->RemoveField(TEXT("ucm_commands"));S->SetBoolField(TEXT("jumping"),true);
        Manual.Step(S,Chat,Intent,Error);TestFalse(TEXT("One-shot does not cancel active jump"),Intent->HasField(TEXT("action")));
        S->SetBoolField(TEXT("jumping"),false);Manual.Step(S,Chat,Intent,Error);
        TestEqual(TEXT("One-shot stops without starting saved hunt"),Intent->GetStringField(TEXT("action")),FString(TEXT("stop")));
    }
    {
        auto Jump=Compile(TEXT("/vt jump 90 true 600 strafeleft"));TestEqual(TEXT("VT heading jump compiles"),Issues.Num(),0);
        FACEPluginVM J;J.Load(Script,Error);TSharedPtr<FJsonObject> I;TestTrue(TEXT("VT jump executes"),J.Step(S,Jump,I,Error));
        if(I){TestEqual(TEXT("Jump retains explicit converted heading"),I->GetNumberField(TEXT("heading")),180.);TestFalse(TEXT("Explicit heading does not become current heading"),I->GetBoolField(TEXT("current_heading")));TestEqual(TEXT("Jump milliseconds become charge fraction"),I->GetNumberField(TEXT("charge")),.6);TestEqual(TEXT("Left strafe retained"),I->GetNumberField(TEXT("strafe")),-1.);TestTrue(TEXT("Shift jump retained"),I->GetBoolField(TEXT("walk_jump")));}
        for (const FString Direction : {TEXT("standing"), TEXT("backward"), TEXT("backward straferight"), TEXT("forward strafeleft")})
        {
            auto ManualProfile = AdapterJSON(TEXT(R"({"ucm_command_only":true})"));
            auto Command = ACEVTProfile::CompileCommand(TEXT("/acueucm jump 361 false 400 ") + Direction, Issues);
            if (!TestTrue(TEXT("UB jump direction compiles"), Command.IsValid() && Issues.IsEmpty())) return false;
            ManualProfile->SetArrayField(TEXT("ucm_commands"), {MakeShared<FJsonValueObject>(Command)});
            FACEPluginVM JumpVM;
            TSharedPtr<FJsonObject> Output;
            if (!JumpVM.Load(Script, Error) || !JumpVM.Step(S, ManualProfile, Output, Error) || !Output)
            { AddError(TEXT("Could not execute UB jump: ") + Error); return false; }
            TestEqual(TEXT("Manual command issues jump"), Output->GetStringField(TEXT("action")), FString(TEXT("jump")));
            TestEqual(Direction, Output->GetNumberField(TEXT("forward")), Direction.StartsWith(TEXT("forward")) ? 1. : Direction.StartsWith(TEXT("backward")) ? -1. : 0.);
            TestEqual(TEXT("Requested sideways motion"), Output->GetNumberField(TEXT("strafe")), Direction.EndsWith(TEXT("strafeleft")) ? -1. : Direction.EndsWith(TEXT("straferight")) ? 1. : 0.);
            TestTrue(TEXT("Retains player heading"), Output->GetBoolField(TEXT("current_heading")));
            TestEqual(TEXT("Retains jump charge"), Output->GetNumberField(TEXT("charge")), .4);
        }
        auto Current=Compile(TEXT("/vt jump 700 false 1000"));TestEqual(TEXT("Common current-heading jump compiles"),Issues.Num(),0);
        FACEPluginVM K;K.Load(Script,Error);K.Step(S,Current,I,Error);if(I)TestTrue(TEXT("700 sentinel uses current heading"),I->GetBoolField(TEXT("current_heading")));
    }
    TestTrue(TEXT("Give executes"),VM.Step(S,Give,Intent,Error));if(!Intent){AddError(Error);return false;}
    TestEqual(TEXT("Normal give intent"),Intent->GetStringField(TEXT("action")),FString(TEXT("give")));TestEqual(TEXT("Give one item"),Intent->GetNumberField(TEXT("amount")),1.);
    VM.Step(S,Give,Intent,Error);TestFalse(TEXT("Give not repeated while waiting"),Intent->HasField(TEXT("action")));
    S->SetNumberField(TEXT("inventory_failure_serial"),1);S->SetNumberField(TEXT("inventory_failure_item"),9);S->SetNumberField(TEXT("inventory_failure_error"),3);VM.Step(S,Give,Intent,Error);TestEqual(TEXT("Rejected give pauses the meta"),Intent->GetStringField(TEXT("action")),FString(TEXT("activity_failed")));
    S->SetNumberField(TEXT("action_error"),0);
    auto Use=Compile(TEXT("/vt mexec actiontryuseitem[wobjectfindnearestbyobjectclass[37]]"));TestEqual(TEXT("World expression compiles"),Issues.Num(),0);
    {
        FACEPosition Position;Position.CellId=2139029505;Position.Location.X=84;Position.Location.Y=84;Position.Location.Z=12;
        TMap<int32,FACEWorldObject> Objects;
        FACEWorldObject& Collector=Objects.Add(10);
        Collector.Guid=10;Collector.Name=TEXT("Collector");Collector.ItemType=ACEItemType::Creature;
        Collector.bHasServerPhysicsDescription=true;Collector.bHasPosition=true;Collector.Position=Position;
        Collector.Position.Location.X+=1;
        ACEPluginLandscape::FWorld World{&Objects,1,Position};
        TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
        FACEPluginVM UseVM;
        if(!UseVM.Load(Script,Error)||!UseVM.Step(S,Use,Intent,Error)||!Intent)
        {AddError(TEXT("Nearest NPC expression failed: ")+Error);return false;}
        TestEqual(TEXT("Expression resolves NPC and uses it"),Intent->GetNumberField(TEXT("item")),10.);
    }
    auto Nav=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"open_doors":true,"route":[{"cell":2139029505,"x":90,"y":84,"z":12}]})"));
    S->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"id":21,"name":"Door","object_class":26,"cell":2139029505,"x":85,"y":84,"z":12,"distance":1,"door_open":false})")))});
    FACEPluginVM N;N.Load(Script,Error);N.Step(S,Nav,Intent,Error);TestEqual(TEXT("Closed door on route is used before walking"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
    S->GetArrayField(TEXT("route_objects"))[0]->AsObject()->SetBoolField(TEXT("door_open"),true);S->SetNumberField(TEXT("time"),102);N.Step(S,Nav,Intent,Error);TestEqual(TEXT("Walk resumes after door opens"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
    // A and B can refer to each other without recursive JSON or unbounded import.
    const FString Folder=FPaths::ProjectSavedDir()/TEXT("Tests/VTDependencies")/FGuid::NewGuid().ToString();IFileManager::Get().MakeDirectory(*Folder,true);
    FFileHelper::SaveStringToFile(CommandMetaFile(TEXT("/vt meta load B")),*(Folder/TEXT("A.met")));
    FFileHelper::SaveStringToFile(CommandMetaFile(TEXT("/vt meta load A")),*(Folder/TEXT("B.met")));
    auto Graph=ACEVTProfile::ConvertFile(Folder/TEXT("A.met"),Issues);TestEqual(TEXT("Cyclic dependencies compile once"),Issues.Num(),0);
    TestEqual(TEXT("Two named profiles archived"),Graph->GetObjectField(TEXT("vt_library"))->Values.Num(),2);
    TestEqual(TEXT("Linked profile command migrated"),Graph->GetObjectField(TEXT("vt_library"))->GetObjectField(TEXT("b.met"))->GetArrayField(TEXT("vt_meta"))[0]->AsObject()->GetObjectField(TEXT("action"))->GetStringField(TEXT("value")),FString(TEXT("/acueucm meta load A")));
    FFileHelper::SaveStringToFile(CommandMetaFile(TEXT("/vt meta load Missing")),*(Folder/TEXT("B.met")));
    ACEVTProfile::ConvertFile(Folder/TEXT("A.met"),Issues);TestTrue(TEXT("Missing transitive dependency blocks activation"),Issues.Num()>0);
    TestTrue(TEXT("Names the missing dependency"),Issues.ContainsByPredicate([](const FString& Issue){return Issue.Equals(TEXT("Missing dependency: Missing.met"),ESearchCase::IgnoreCase);}));
    {
        auto Write=[&](const FString& Name,const FString& Text){return FFileHelper::SaveStringToFile(Text,*(Folder/Name));};
        Write(TEXT("Scoped.met"),CommandMetaFile(TEXT("/vt settings loadchar LumChain")));
        for(const auto* File:{TEXT("--Reawakener_InfiniteLeaftide_LumChain.usd"),TEXT("--Other_Schneenanigans_LumChain.usd"),TEXT("LumChain.usd")})Write(File,TEXT("0\n"));
        auto Scoped=ACEVTProfile::ConvertFile(Folder/TEXT("Scoped.met"),Issues,TEXT("Reawakener"),TEXT("InfiniteLeaftide"));
        if(!TestTrue(TEXT("Character archive imports"),Scoped.IsValid()&&Issues.IsEmpty()))return false;
        auto Library=Scoped->GetObjectField(TEXT("vt_library"));
        TestTrue(TEXT("Archive contains exactly its own character settings"),Library->Values.Num()==2&&Library->HasField(TEXT("--reawakener_infiniteleaftide_lumchain.usd")));
        ACEVTProfile::ConvertFile(Folder/TEXT("Scoped.met"),Issues,TEXT("Reawakener"),TEXT("Schneenanigans"));
        TestTrue(TEXT("Other worlds, characters and global files cannot substitute"),Issues.ContainsByPredicate([](const FString& Issue){return Issue.Contains(TEXT("--reawakener_schneenanigans_lumchain.usd"));}));
        TArray<FString> Parse;auto Cmd=ACEVTProfile::CompileCommand(TEXT("/vt settings loadchar LumChain"),Parse);
        TestTrue(TEXT("Compiled runtime command retains character scope"),Parse.IsEmpty()&&Cmd->GetStringField(TEXT("kind"))==TEXT("character_usd"));
        TestEqual(TEXT("Empty suffix selects character default"),ACEVTProfile::CharacterSettingsFilename(TEXT("Reawakener"),TEXT("Schneenanigans"),TEXT("")),FString(TEXT("--reawakener_schneenanigans.usd")));
    }
    // A retail dispatcher can name more than 64 profiles. End in a cycle.
    for(int32 Index=0;Index<91;++Index)
    {
        const FString File=FString::Printf(TEXT("Link%d.met"),Index);
        const FString Command=FString::Printf(TEXT("/vt meta load Link%d"),(Index+1)%91);
        FFileHelper::SaveStringToFile(CommandMetaFile(Command),*(Folder/File));
    }
    auto Large=ACEVTProfile::ConvertFile(Folder/TEXT("Link0.met"),Issues);
    TestEqual(TEXT("Ninety-one connected profiles import without recursion"),Issues.Num(),0);
    const TSharedPtr<FJsonObject>* LargeLibrary=nullptr;
    if(TestTrue(TEXT("Large dispatcher library exists"),Large->TryGetObjectField(TEXT("vt_library"),LargeLibrary)))
        TestEqual(TEXT("Each linked profile appears once"),(*LargeLibrary)->Values.Num(),91);
    // Extend the same chain to the exact graph bound, then add one more file.
    for(int32 Index=90;Index<=256;++Index)
    {
        const FString File=FString::Printf(TEXT("Link%d.met"),Index);
        const int32 Next=Index>=255?0:Index+1;
        FFileHelper::SaveStringToFile(CommandMetaFile(FString::Printf(TEXT("/vt meta load Link%d"),Next)),*(Folder/File));
    }
    ACEVTProfile::ConvertFile(Folder/TEXT("Link0.met"),Issues);
    TestEqual(TEXT("All 256 distinct nodes fit"),Issues.Num(),0);
    FFileHelper::SaveStringToFile(CommandMetaFile(TEXT("/vt meta load Link256")),*(Folder/TEXT("Link255.met")));
    ACEVTProfile::ConvertFile(Folder/TEXT("Link0.met"),Issues);
    TestTrue(TEXT("The next distinct file triggers the graph limit"),Issues.Contains(TEXT("Profile graph exceeds 256 files")));
    {
        TArray<uint8> Oversized;
        Oversized.SetNumZeroed(4*1024*1024+1);
        FFileHelper::SaveArrayToFile(Oversized,*(Folder/TEXT("Oversized.met")));
        ACEVTProfile::ConvertFile(Folder/TEXT("Oversized.met"),Issues);
        TestTrue(TEXT("An existing oversized file has a distinct diagnostic"),Issues.Contains(TEXT("Dependency exceeds 4 MiB: Oversized.met")));
    }
    TArray<FString> Bad;ACEVTProfile::CompileCommand(TEXT("/vt meta load ../outside"),Bad);TestTrue(TEXT("Profile reference cannot escape its import folder"),Bad.Num()>0);
    // Reloading a NAV must reset an old embedded route and its pending action.
    {
        FACEPluginVM Reload;Reload.Load(Script,Error);auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":84,"y":84,"z":12}})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"route":[],"vt_meta":[{"state":"Default","condition":{"type":1},"action":{"type":4,"route":{"route":[{"kind":"pause","legacy":true,"seconds":10,"cell":2139029505,"x":84,"y":84,"z":12}]}}}]})"));
        TestTrue(TEXT("Embedded pause begins"),Reload.Step(Snap,Profile,Intent,Error));
        Profile->SetNumberField(TEXT("vt_revision"),1);Profile->SetStringField(TEXT("vt_loaded_kind"),TEXT("nav"));
        Profile->SetArrayField(TEXT("route"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"cell":2139029505,"x":90,"y":84,"z":12})")))});
        TestTrue(TEXT("Loaded route executes"),Reload.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(TEXT("New NAV clears pending pause and old overlay route"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
    }
    {
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"action_serial":0,"container":100,"container_is_corpse":true,"inventory":[],"known_spells":[1],"contents":[{"id":99,"wcid":500,"name":"Unknown Scroll","type":8192,"object_class":42,"spell":6150,"scroll_can_learn":true,"identified":true,"count":1}]})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"read_unknown_scrolls":true,"loot_rules":[{"action":"skip"}]})"));
        FACEPluginVM Scrolls;Scrolls.Load(Script,Error);TestTrue(TEXT("Automatic scroll pickup executes"),Scrolls.Step(Snap,Profile,Intent,Error));
        TestEqual(TEXT("Learnable unknown scroll precedes skip rule"),Intent->GetStringField(TEXT("action")),FString(TEXT("loot")));
        Snap->SetArrayField(TEXT("inventory"),Snap->GetArrayField(TEXT("contents")));Snap->SetArrayField(TEXT("contents"),{});
        Scrolls.Step(Snap,Profile,Intent,Error);TestEqual(TEXT("Confirmed transfer closes corpse before reading"),Intent->GetStringField(TEXT("action")),FString(TEXT("close_corpse")));
        Snap->SetNumberField(TEXT("container"),0);Scrolls.Step(Snap,Profile,Intent,Error);TestEqual(TEXT("Reads only the newly received scroll"),Intent->GetStringField(TEXT("action")),FString(TEXT("read")));
        Scrolls.Step(Snap,Profile,Intent,Error);TestFalse(TEXT("Reading waits for completion"),Intent->HasField(TEXT("action")));
        Snap->SetArrayField(TEXT("inventory"),{});Snap->SetArrayField(TEXT("known_spells"),{MakeShared<FJsonValueNumber>(6150)});Scrolls.Step(Snap,Profile,Intent,Error);TestFalse(TEXT("Successful learning finishes without retry"),Intent->HasField(TEXT("action")));
        Snap->SetNumberField(TEXT("container"),100);Snap->SetArrayField(TEXT("contents"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"id":101,"wcid":500,"name":"Another Copy","object_class":42,"spell":6150,"scroll_can_learn":true,"count":1})")))});
        for(int Case=0;Case<4;++Case)
        {
            auto Scenario=MakeShared<FJsonObject>(*Snap);auto Item=MakeShared<FJsonObject>(*Snap->GetArrayField(TEXT("contents"))[0]->AsObject());Scenario->SetArrayField(TEXT("contents"),{MakeShared<FJsonValueObject>(Item)});
            if(Case>0)Scenario->SetArrayField(TEXT("known_spells"),{});
            if(Case==1)Item->SetBoolField(TEXT("scroll_can_learn"),false);
            if(Case==2)Scenario->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Item)});
            if(Case==3)Profile->SetBoolField(TEXT("read_unknown_scrolls"),false);
            FACEPluginVM Excluded;Excluded.Load(Script,Error);Excluded.Step(Scenario,Profile,Intent,Error);
            TestEqual(*FString::Printf(TEXT("Known, too difficult, duplicate, or disabled scroll case %d uses skip"),Case),Intent->GetStringField(TEXT("action")),FString(TEXT("close_corpse")));
        }
    }
    // An owned unknown scroll can survive a busy response or a previous run.
    // UseDone alone is not evidence that its spell was learned.
    for(bool BusyError:{false,true})
    {
        FACEPluginVM Reads;Reads.Load(Script,Error);
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"action_serial":0,"action_error":0,"container":0,"inventory":[{"id":99,"wcid":500,"name":"Scroll","object_class":42,"spell":6150,"scroll_can_learn":true,"resource_available":true,"count":1}],"known_spells":[]})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"read_unknown_scrolls":true})"));
        auto Step=[&](){TestTrue(TEXT("Scroll retry policy executes"),Reads.Step(Snap,Profile,Intent,Error));return Intent&&Intent->HasField(TEXT("action"))?Intent->GetStringField(TEXT("action")):FString();};
        TestEqual(TEXT("Restart recovers an unread carried scroll"),Step(),FString(TEXT("read")));
        Snap->SetNumberField(TEXT("action_serial"),1);Snap->SetNumberField(TEXT("action_error"),BusyError?0x3c:0);
        auto Receipt=AdapterJSON(TEXT(R"({"type":"use","source":98,"action_serial":1,"requested_at":100,"error":0})"));Receipt->SetNumberField(TEXT("error"),BusyError?0x3c:0);
        Snap->SetArrayField(TEXT("action_events"),{MakeShared<FJsonValueObject>(Receipt)});Step();
        Snap->SetNumberField(TEXT("time"),101);TestTrue(TEXT("Unrelated completion cannot finish scroll reading"),Step().IsEmpty());
        Snap->SetNumberField(TEXT("time"),100);Receipt->SetNumberField(TEXT("source"),99);
        TestTrue(TEXT("A use completion cannot discard an unlearned scroll"),Step().IsEmpty());
        Snap->SetNumberField(TEXT("time"),101);Step();
        Snap->SetNumberField(TEXT("time"),104);
        TestEqual(TEXT("Rejected or unconfirmed read is retried"),Step(),FString(TEXT("read")));
        Snap->SetArrayField(TEXT("known_spells"),{MakeShared<FJsonValueNumber>(6150)});
        TestTrue(TEXT("Learning confirmation prevents another read even before removal arrives"),Step().IsEmpty());
        Snap->SetNumberField(TEXT("time"),200);TestTrue(TEXT("Known carried copy is never consumed again"),Step().IsEmpty());

        FACEPluginVM Bounded;Bounded.Load(Script,Error);Snap->SetArrayField(TEXT("known_spells"),{});Snap->SetNumberField(TEXT("action_serial"),0);
        for(int Attempt=1;Attempt<=3;++Attempt)
        {
            Snap->SetNumberField(TEXT("time"),200+Attempt*10);Bounded.Step(Snap,Profile,Intent,Error);
            TestEqual(TEXT("Bounded retry sends a read"),Intent->GetStringField(TEXT("action")),FString(TEXT("read")));
            Snap->SetNumberField(TEXT("action_serial"),Attempt);Snap->SetNumberField(TEXT("action_error"),0x3c);
            Receipt->SetNumberField(TEXT("action_serial"),Attempt);Receipt->SetNumberField(TEXT("requested_at"),200+Attempt*10);Receipt->SetNumberField(TEXT("error"),0x3c);
            Bounded.Step(Snap,Profile,Intent,Error);
        }
        TestEqual(TEXT("Third failure is reported without stopping UCM"),Intent->GetStringField(TEXT("action")),FString(TEXT("activity_failed")));
        Snap->SetNumberField(TEXT("time"),300);Bounded.Step(Snap,Profile,Intent,Error);
        TestFalse(TEXT("Repeatedly rejected scroll cannot create an endless loop"),Intent->HasField(TEXT("action")));
        for(const FString Exclusion:{TEXT("retained"),TEXT("equipped"),TEXT("unavailable"),TEXT("unlearnable"),TEXT("disabled")})
        {
            FACEPluginVM Excluded;Excluded.Load(Script,Error);auto S2=MakeShared<FJsonObject>(*Snap);auto P2=MakeShared<FJsonObject>(*Profile);
            auto Item=MakeShared<FJsonObject>(*Snap->GetArrayField(TEXT("inventory"))[0]->AsObject());S2->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Item)});
            if(Exclusion==TEXT("disabled"))P2->SetBoolField(TEXT("read_unknown_scrolls"),false);
            else if(Exclusion==TEXT("unavailable"))Item->SetBoolField(TEXT("resource_available"),false);
            else if(Exclusion==TEXT("unlearnable"))Item->SetBoolField(TEXT("scroll_can_learn"),false);
            else Item->SetBoolField(Exclusion,true);
            Excluded.Step(S2,P2,Intent,Error);TestFalse(TEXT("Protected or unauthorized inventory scroll stays untouched"),Intent->HasField(TEXT("action")));
        }
    }
    for(const FString Action:{TEXT("salvage"),TEXT("sell"),TEXT("read")})
    {
        FACEPluginVM Loot;Loot.Load(Script,Error);
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"action_serial":0,"container":100,"container_is_corpse":true,"inventory":[{"id":42,"wcid":42,"name":"Ust","object_class":40,"count":1}],"contents":[{"id":99,"wcid":500,"name":"Loot","count":1,"identified":true}],"corpses":[{"id":101,"name":"Next corpse","distance":1}]})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"loot_rules":[{"action":"keep"}]})"));
        Profile->GetArrayField(TEXT("loot_rules"))[0]->AsObject()->SetStringField(TEXT("action"),Action);
        Snap->GetArrayField(TEXT("contents"))[0]->AsObject()->SetNumberField(TEXT("material"),59);
        Snap->GetArrayField(TEXT("contents"))[0]->AsObject()->SetNumberField(TEXT("workmanship"),5);
        TestTrue(TEXT("Loot action transfers first"),Loot.Step(Snap,Profile,Intent,Error));if(!Intent){AddError(Error);continue;}
        TestEqual(TEXT("Loot uses normal transfer"),Intent->GetStringField(TEXT("action")),FString(TEXT("loot")));
        auto Owned=Snap->GetArrayField(TEXT("inventory"));Owned.Add(Snap->GetArrayField(TEXT("contents"))[0]);Snap->SetArrayField(TEXT("inventory"),Owned);Snap->SetArrayField(TEXT("contents"),{});
        TestTrue(TEXT("Confirmed transfer closes corpse"),Loot.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(TEXT("Close before post-loot action"),Intent->GetStringField(TEXT("action")),FString(TEXT("close_corpse")));
        Snap->SetNumberField(TEXT("container"),0);if(Action==TEXT("sell"))Snap->SetNumberField(TEXT("vendor"),50);
        TestTrue(TEXT("Post-loot action executes"),Loot.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(TEXT("Pending item processed before next corpse"),Intent->GetStringField(TEXT("action")),Action);
        TestTrue(TEXT("Wait for server completion"),Loot.Step(Snap,Profile,Intent,Error));if(Intent)TestFalse(TEXT("No duplicate destructive request"),Intent->HasField(TEXT("action")));
        Snap->SetNumberField(TEXT("time"),120);TestTrue(TEXT("Unchanged item timeout handled"),Loot.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(TEXT("Timeout pauses its activity instead of selling again"),Intent->GetStringField(TEXT("action")),FString(TEXT("activity_failed")));
    }
    for(int Type:{2000,2001,2003,2005,2006,2008,17})
    {
        FACEPluginVM Rules;Rules.Load(Script,Error);
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"container":100,"inventory":[],"contents":[{"id":99,"wcid":500,"name":"Weapon","count":1,"identified":true,"object_class":1,"spell_ids":[6089,6091],"palettes":[67108865],"int_properties":{"218103842":40,"171":9,"179":1,"131":1},"float_properties":{"167772171":0.2,"167772174":2,"29":1.2}}]})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"loot_rules":[{"action":"keep","conditions":[{"field":"legacy","key":0,"args":[]}]}]})"));
        auto Rule=Profile->GetArrayField(TEXT("loot_rules"))[0]->AsObject()->GetArrayField(TEXT("conditions"))[0]->AsObject();Rule->SetNumberField(TEXT("key"),Type);
        TArray<TSharedPtr<FJsonValue>> Args;auto Add=[&](double V){Args.Add(MakeShared<FJsonValueNumber>(V));};
        if(Type==2003){Add(50);Add(218103842);}else if(Type==2005){Add(1.28);Add(29);}else if(Type==17){Add(0);Add(1);}else {Add(Type==2001?80:Type==2000?45:70);if(Type==2008){Add(1.28);Add(0);}}
        if(Type==2001)Snap->GetArrayField(TEXT("contents"))[0]->AsObject()->SetNumberField(TEXT("object_class"),9);
        Rule->SetArrayField(TEXT("args"),Args);TestTrue(TEXT("Computed loot rule executes"),Rules.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(*FString::Printf(TEXT("Classic computed rule %d chooses matching item"),Type),Intent->GetStringField(TEXT("action")),FString(TEXT("loot")));
    }
    {
        auto Doc=ACEVTProfile::Read(TEXT("UTL\n1\n0\n"),TEXT("utl"),Error);auto Block=MakeShared<FJsonObject>();Block->SetStringField(TEXT("name"),TEXT("SalvageCombine"));Block->SetStringField(TEXT("body"),TEXT("1\n1-6,7-8,9,10\n1\n6\n1-10\n1\n6\n10000\n"));Doc->SetArrayField(TEXT("extras"),{MakeShared<FJsonValueObject>(Block)});
        const auto Converted=ACEVTProfile::Convert(Doc,Issues);TestEqual(TEXT("Salvage group and value policy imports"),Issues.Num(),0);
        TestEqual(TEXT("Material threshold retained"),Converted->GetObjectField(TEXT("salvage_policy"))->GetObjectField(TEXT("values"))->GetNumberField(TEXT("6")),10000.);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","salvage_combine":true})"));Profile->SetObjectField(TEXT("salvage_policy"),Converted->GetObjectField(TEXT("salvage_policy")));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[{"id":1,"object_class":40},{"id":2,"object_class":39,"material":6,"structure":40,"workmanship":3,"value":100},{"id":3,"object_class":39,"material":6,"structure":40,"workmanship":7,"value":100},{"id":4,"object_class":39,"material":6,"structure":100,"workmanship":7,"value":100000}]})"));
        FACEPluginVM Combine;Combine.Load(Script,Error);TestTrue(TEXT("Salvage plan runs"),Combine.Step(Snap,Profile,Intent,Error));if(Intent){TestEqual(TEXT("Combines partial bags below value target"),Intent->GetStringField(TEXT("action")),FString(TEXT("combine_salvage")));TestEqual(TEXT("Full bag excluded"),Intent->GetStringField(TEXT("items")),FString(TEXT("2,3")));}
        Combine.Step(Snap,Profile,Intent,Error);if(Intent)TestFalse(TEXT("Combine waits for removal"),Intent->HasField(TEXT("action")));
    }
    {
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","radius":48,"vt_meta":[{"state":"Default","condition":{"type":1},"action":{"type":11,"key":"radius","boolean":false,"scale":240,"properties":{"v":"radius"}}},{"state":"Default","condition":{"type":26,"expression":{"op":"==","left":{"op":"call","name":"getvar","args":[{"op":"literal","value":"radius"}]},"right":{"op":"literal","value":0.2}}},"action":{"type":2,"command":{"op":"say","text":"units verified"}}}]})"));
        FACEPluginVM Options;Options.Load(Script,Error);TestTrue(TEXT("VT option get executes"),Options.Step(S,Profile,Intent,Error));if(Intent)TestEqual(TEXT("Range option converts meters to VT coordinates"),Intent->GetStringField(TEXT("text")),FString(TEXT("units verified")));
        TArray<FString> Problems;auto Face=ACEVTProfile::CompileCommand(TEXT("/mt face 270"),Problems);TestEqual(TEXT("Face heading uses native axis conversion"),Face->GetNumberField(TEXT("heading")),0.);
        auto Jump=ACEVTProfile::CompileCommand(TEXT("/mt sjumpw 750"),Problems);TestEqual(TEXT("Jump hold milliseconds becomes charge"),Jump->GetNumberField(TEXT("charge")),.75);TestTrue(TEXT("Shift jump walks"),Jump->GetBoolField(TEXT("walk_jump")));
        auto UseWorld=ACEVTProfile::CompileCommand(TEXT("/mt uselp Chest"),Problems);TestEqual(TEXT("Landscape use cannot resolve an inventory item"),UseWorld->GetStringField(TEXT("scope")),FString(TEXT("world")));TestEqual(TEXT("Native action commands compile"),Problems.Num(),0);
    }
    // Assert decisions as well as compilation: operator semantics control whole routes.
    const TArray<TPair<FString,FString>> Expressions={
        {TEXT("setvar[flag,0];0&&setvar[flag,1]"),TEXT("getvar[flag]==1")},
        {TEXT("setvar[result,`ABC`==abc]"),TEXT("getvar[result]==1")},
        {TEXT("setvar[result,1||0&&0]"),TEXT("getvar[result]==0")},
        {TEXT("setvar[result,`ABC`#`^ab`]"),TEXT("getvar[result]==1")},
        {TEXT("setvar[result,cstr[7] + ` points`]"),TEXT("getvar[result]==`7 points`")}
    };
    for(const auto& Expression:Expressions)
    {
        TArray<FString> Problems;auto Command=ACEVTProfile::CompileCommand(TEXT("/vt mexec ")+Expression.Key,Problems);
        TestEqual(TEXT("Legacy operators and quoted strings compile"),Problems.Num(),0);
        auto Check=ACEVTProfile::CompileCommand(TEXT("/vt mexec ")+Expression.Value,Problems);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","vt_meta":[{"state":"Default","condition":{"type":1},"action":{"type":2}},{"state":"Default","condition":{"type":26},"action":{"type":2,"command":{"op":"say","text":"matched"}}}]})"));
        Profile->GetArrayField(TEXT("vt_meta"))[0]->AsObject()->GetObjectField(TEXT("action"))->SetObjectField(TEXT("command"),Command);
        Profile->GetArrayField(TEXT("vt_meta"))[1]->AsObject()->GetObjectField(TEXT("condition"))->SetObjectField(TEXT("expression"),Check->GetObjectField(TEXT("expression")));
        FACEPluginVM VMExpression;VMExpression.Load(Script,Error);TestTrue(TEXT("Expression policy executes"),VMExpression.Step(S,Profile,Intent,Error));
        if(Intent)TestEqual(*Expression.Key,Intent->GetStringField(TEXT("text")),FString(TEXT("matched")));
    }
    {
        FACEPluginVM Rare;Rare.Load(Script,Error);
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":20,"distance":1,"targets":[{"id":20,"distance":1,"name":"Monster"}],"corpses":[{"id":10,"distance":1,"name":"Ordinary corpse","identified":true,"rare":false},{"id":11,"distance":2,"name":"Rare corpse","identified":true,"rare":true}]})"));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"melee","looting":true,"loot_only_rare":true,"loot_priority":true,"loot_rules":[{"action":"keep"}]})"));
        TestTrue(TEXT("Rare corpse priority policy executes"),Rare.Step(Snap,Profile,Intent,Error));
        if(Intent){TestEqual(TEXT("Loot priority precedes combat"),Intent->GetStringField(TEXT("action")),FString(TEXT("open_corpse")));TestEqual(TEXT("Ordinary corpse skipped"),Intent->GetNumberField(TEXT("item")),11.);}
    }
    {
        FACEPluginVM Dialog;Dialog.Load(Script,Error);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","vt_meta":[{"state":"Default","condition":{"type":1},"action":{"type":3,"children":[{"type":2,"command":{"op":"use","item":"Collector"}},{"type":2,"command":{"op":"confirm","accept":true}}]}}]})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"action_serial":0,"route_objects":[{"id":10,"name":"Collector"}]})"));
        Dialog.Step(Snap,Profile,Intent,Error);if(Intent)TestEqual(TEXT("Interaction precedes confirmation"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
        Snap->SetBoolField(TEXT("busy"),true);Snap->SetBoolField(TEXT("ready"),false);Snap->SetArrayField(TEXT("confirmations"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"type":5,"context":123})")))});
        Dialog.Step(Snap,Profile,Intent,Error);if(Intent)TestFalse(TEXT("Confirmation isn't discarded during host cooldown"),Intent->HasField(TEXT("action")));
        Snap->SetBoolField(TEXT("ready"),true);Dialog.Step(Snap,Profile,Intent,Error);if(Intent){TestEqual(TEXT("Confirmation can complete pending use"),Intent->GetStringField(TEXT("action")),FString(TEXT("confirm")));TestEqual(TEXT("Exact dialog context returned"),Intent->GetNumberField(TEXT("context")),123.);}
    }
    {
        FACEPluginVM Partial;Partial.Load(Script,Error);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","looting":true,"loot_rules":[{"action":"sell","keep_up_to":1}]})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"container":10,"container_is_corpse":true,"inventory":[],"contents":[{"id":99,"wcid":500,"name":"Stack","count":5,"identified":true}]})"));
        Partial.Step(Snap,Profile,Intent,Error);if(Intent)TestEqual(TEXT("Partial transfer requests selected count"),Intent->GetNumberField(TEXT("amount")),1.);
        Snap->GetArrayField(TEXT("contents"))[0]->AsObject()->SetNumberField(TEXT("count"),4);
        Snap->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"id":100,"wcid":500,"name":"Split stack","count":1})")))});
        Partial.Step(Snap,Profile,Intent,Error);Snap->SetNumberField(TEXT("container"),0);Snap->SetNumberField(TEXT("vendor"),50);Partial.Step(Snap,Profile,Intent,Error);
        if(Intent){TestEqual(TEXT("Split GUID is used for sale"),Intent->GetStringField(TEXT("action")),FString(TEXT("sell")));TestEqual(TEXT("Original corpse stack never sold"),Intent->GetNumberField(TEXT("item")),100.);}
    }
    {
        FACEPluginVM Buff;Buff.Load(Script,Error);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":true,"recovery":false,"combat":"off"})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"action_serial":0,"spells":[{"id":20,"name":"Strength Self","category":1,"power":50,"skill":300,"known":true,"self_buff":true}]})"));
        Buff.Step(Snap,Profile,Intent,Error);if(Intent)TestEqual(TEXT("Initial buff attempt"),Intent->GetStringField(TEXT("action")),FString(TEXT("cast")));
        Snap->SetNumberField(TEXT("action_serial"),1);Snap->SetNumberField(TEXT("last_spell"),20);Snap->SetNumberField(TEXT("action_error"),1024);Snap->SetNumberField(TEXT("time"),105);
        Buff.Step(Snap,Profile,Intent,Error);if(Intent)TestFalse(TEXT("Unavailable buff tier does not stop the scheduler"),Intent->HasField(TEXT("action")));
    }
    {
        FACEPluginVM Crossing;
        TestTrue(TEXT("Portal follow policy loads"),Crossing.Load(Script,Error));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"follow_id":8})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":0,"y":0,"z":12},"route_objects":[],"follow_portal":{"leader_id":8,"leader_name":"Friend","id":1879048193,"name":"Departure","cell":2139029505,"x":5,"y":6,"z":12}})"));
        auto Step=[&]()
        {
            Snap->SetNumberField(TEXT("time"),Snap->GetNumberField(TEXT("time"))+1);
            if(!TestTrue(*Error,Crossing.Step(Snap,Profile,Intent,Error))||!Intent)return FString(TEXT("error"));
            FString Action;Intent->TryGetStringField(TEXT("action"),Action);return Action;
        };
        TestTrue(TEXT("Disabled by default"),Step().IsEmpty());
        Profile->SetBoolField(TEXT("follow_portals"),true);
        Profile->SetNumberField(TEXT("follow_id"),9);
        TestTrue(TEXT("Other players cannot cause portal use"),Step().IsEmpty());
        Profile->SetNumberField(TEXT("follow_id"),8);
        TestEqual(TEXT("Direct follow uses the source portal"),Step(),FString(TEXT("use_world")));
        if(Intent)TestEqual(TEXT("Uses the observed portal ID"),Intent->GetNumberField(TEXT("item")),1879048193.);
        Snap->RemoveField(TEXT("follow_portal"));
        TestTrue(TEXT("A missing leader alone does not trigger use"),Step().IsEmpty());
        Profile->SetStringField(TEXT("follow_name"),TEXT("Friend"));
        Profile->SetBoolField(TEXT("follow_corners"),true);
        auto Leader=AdapterJSON(TEXT(R"({"id":8,"object_class":24,"name":"Friend","distance":5,"cell":2139029505,"x":5,"y":0,"z":12})"));
        Snap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(Leader)});
        TestEqual(TEXT("Follow starts on the approach leg"),Step(),FString(TEXT("move")));
        Snap->SetArrayField(TEXT("route_objects"),{});
        Snap->SetObjectField(TEXT("follow_portal"),AdapterJSON(TEXT(R"({"leader_id":8,"leader_name":"Friend","id":1879048193,"name":"Departure","cell":2139029505,"x":5,"y":6,"z":12})")));
        TestEqual(TEXT("The follower finishes the bend before entering"),Step(),FString(TEXT("move")));
        if(Intent)TestEqual(TEXT("Corner preserved"),Intent->GetNumberField(TEXT("y")),0.);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("x"),5);
        TestEqual(TEXT("Name-based corner follow hands off to Use"),Step(),FString(TEXT("use_world")));
        Snap->RemoveField(TEXT("follow_portal"));
        Snap->SetNumberField(TEXT("teleport_sequence"),1);
        TestTrue(TEXT("The old trail is discarded after arrival"),Step().IsEmpty());
        Leader->SetNumberField(TEXT("y"),9);
        Snap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(Leader)});
        TestEqual(TEXT("Follows again after the leader materializes"),Step(),FString(TEXT("move")));
    }
    {
        FACEPluginVM Follow;Follow.Load(Script,Error);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"follow_corners":true,"follow_id":8})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":2139029505,"x":0,"y":0,"z":12},"route_objects":[{"id":8,"name":"Friend","cell":2139029505,"x":10,"y":0,"z":12,"distance":10}]})"));
        Follow.Step(Snap,Profile,Intent,Error);
        // JSON values are copied into Lua each tick; previous observations stay immutable.
        Snap->GetArrayField(TEXT("route_objects"))[0]->AsObject()->SetNumberField(TEXT("y"),10);Follow.Step(Snap,Profile,Intent,Error);
        if(Intent){TestEqual(TEXT("Follow goes to observed corner before cutting diagonally"),Intent->GetNumberField(TEXT("x")),10.);TestEqual(TEXT("Old corner remains queued"),Intent->GetNumberField(TEXT("y")),0.);}
        auto Leader=Snap->GetArrayField(TEXT("route_objects"))[0]->AsObject();
        Leader->SetNumberField(TEXT("x"),0);Leader->SetNumberField(TEXT("y"),1);Leader->SetNumberField(TEXT("distance"),1);
        TestTrue(*Error,Follow.Step(Snap,Profile,Intent,Error));
        TestEqual(TEXT("Nearby leader across a wall cannot skip the first corner"),Intent->GetNumberField(TEXT("x")),10.);
        TestEqual(TEXT("Nearby returning segment cannot replace the oldest footstep"),Intent->GetNumberField(TEXT("y")),0.);
        Leader->SetBoolField(TEXT("line_of_sight"),false);
        TestTrue(*Error,Follow.Step(Snap,Profile,Intent,Error));
        TestEqual(TEXT("A wall prevents a close pass from discarding the trail"),Intent->GetNumberField(TEXT("x")),10.);
        FACEPluginVM Rejoin;
        TestTrue(TEXT("Rejoin policy loads"),Rejoin.Load(Script,Error));
        Leader->SetNumberField(TEXT("x"),10);Leader->SetNumberField(TEXT("distance"),10);
        TestTrue(*Error,Rejoin.Step(Snap,Profile,Intent,Error));
        Leader->SetNumberField(TEXT("x"),0);Leader->SetNumberField(TEXT("distance"),1);
        Leader->SetBoolField(TEXT("line_of_sight"),true);
        TestTrue(*Error,Rejoin.Step(Snap,Profile,Intent,Error));
        TestFalse(TEXT("Meeting the visible leader ends a stale lap"),Intent->HasField(TEXT("action")));
        Leader->SetNumberField(TEXT("x"),6);Leader->SetNumberField(TEXT("distance"),6);
        TestTrue(*Error,Rejoin.Step(Snap,Profile,Intent,Error));
        TestEqual(TEXT("Leaving the meeting point keeps its turn"),Intent->GetNumberField(TEXT("x")),0.);
        TestEqual(TEXT("The first goal is the meeting point"),Intent->GetNumberField(TEXT("y")),1.);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("y"),1);
        TestTrue(*Error,Rejoin.Step(Snap,Profile,Intent,Error));
        TestEqual(TEXT("After the turn, new movement follows the leader without replaying the lap"),Intent->GetNumberField(TEXT("x")),6.);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("y"),0);
        Leader->SetNumberField(TEXT("x"),0);Leader->SetNumberField(TEXT("distance"),1);
        Leader->RemoveField(TEXT("line_of_sight"));
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("x"),10);
        Follow.Step(Snap,Profile,Intent,Error);
        TestEqual(TEXT("Reaching one corner advances only to the next corner"),Intent->GetNumberField(TEXT("y")),10.);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("y"),10);Leader->SetNumberField(TEXT("distance"),14);
        Follow.Step(Snap,Profile,Intent,Error);
        TestEqual(TEXT("After traversing all corners follow can approach the leader"),Intent->GetNumberField(TEXT("x")),0.);
        TestEqual(TEXT("Corner movement uses a tight arrival radius"),Intent->GetNumberField(TEXT("arrival_radius")),.15);
        // While a cast is pending the host collects target position packets,
        // without copying the entire inventory/spellbook through Lua per packet.
        FACEPluginVM BusyFollow;BusyFollow.Load(Script,Error);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("x"),0);Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("y"),0);
        Snap->SetNumberField(TEXT("follow_motion_target"),8);
        Snap->SetArrayField(TEXT("follow_motion"),AdapterJSON(TEXT(R"({"v":[{"cell":2139029505,"x":10,"y":0,"z":12},{"cell":2139029505,"x":10,"y":10,"z":12}]})"))->GetArrayField(TEXT("v")));
        BusyFollow.Step(Snap,Profile,Intent,Error);
        TestEqual(TEXT("Buffered observations preserve corners crossed during buffing"),Intent->GetNumberField(TEXT("x")),10.);
        TestEqual(TEXT("Buffered path starts with its oldest observation"),Intent->GetNumberField(TEXT("y")),0.);
        Snap->SetArrayField(TEXT("follow_motion"),{});
        FACEPluginVM Straight;Straight.Load(Script,Error);Leader->SetNumberField(TEXT("y"),0);
        for(int32 Sample=0;Sample<2000;++Sample)
        {Leader->SetNumberField(TEXT("x"),10+Sample*.1);TestTrue(*Error,Straight.Step(Snap,Profile,Intent,Error));}
        TestEqual(TEXT("Straight paths coalesce without exhausting the bounded trail"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
        Profile->SetBoolField(TEXT("follow_corners"),false);
        Straight.Step(Snap,Profile,Intent,Error);
        TestEqual(TEXT("Disabling Corners resumes direct following"),Intent->GetNumberField(TEXT("x")),Leader->GetNumberField(TEXT("x")));
    }
    {
        FACEPluginVM GateFollow;TestTrue(TEXT("Door follow loads"),GateFollow.Load(Script,Error));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"open_doors":true,"follow_corners":true,"follow_id":8,"follow_distance":3})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"position":{"cell":30998796,"x":25,"y":-40,"z":0},"route_objects":[{"id":8,"object_class":24,"name":"Friend","cell":30998796,"x":27,"y":-40,"z":0,"distance":2,"line_of_sight":false},{"id":21,"name":"Door","object_class":26,"cell":30998796,"x":26,"y":-40,"z":0,"distance":1,"door_open":false}]})"));
        if(!TestTrue(*Error,GateFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        TestEqual(TEXT("Closed gate inside follow distance still opens"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
        TestEqual(TEXT("Follower uses the gate"),Intent->GetNumberField(TEXT("item")),21.);
        Snap->GetArrayField(TEXT("route_objects"))[1]->AsObject()->SetBoolField(TEXT("door_open"),true);
        auto Leader=Snap->GetArrayField(TEXT("route_objects"))[0]->AsObject();
        Leader->SetBoolField(TEXT("line_of_sight"),true);
        Leader->SetNumberField(TEXT("x"),30);Leader->SetNumberField(TEXT("distance"),5);
        if(!TestTrue(*Error,GateFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        TestEqual(TEXT("Walk through the open gate without toggling it shut"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
    }
    {
        // Red Rat Cave. The characters start on opposite sides of a wall.
        FACEPluginVM WallFollow;TestTrue(TEXT("Cave policy loads"),WallFollow.Load(Script,Error));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"follow_corners":true,"follow_id":8})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"movement_blocked_serial":0,"position":{"cell":30998787,"x":21.8,"y":-31.12,"z":0},"route_objects":[{"id":8,"object_class":24,"name":"Friend","cell":30998785,"x":3,"y":-49.9,"z":0,"distance":26.57,"line_of_sight":false}]})"));
        auto Leader=Snap->GetArrayField(TEXT("route_objects"))[0]->AsObject();
        if(!TestTrue(*Error,WallFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        Snap->SetNumberField(TEXT("movement_blocked_serial"),1);
        Leader->SetNumberField(TEXT("x"),30);Leader->SetNumberField(TEXT("distance"),20);
        if(!TestTrue(*Error,WallFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        TestEqual(TEXT("A blocked follow cannot skip to another hidden step"),Intent->GetNumberField(TEXT("x")),3.);
        Leader->SetBoolField(TEXT("line_of_sight"),true);Leader->SetNumberField(TEXT("y"),-27);
        if(!TestTrue(*Error,WallFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        TestEqual(TEXT("When sight returns, leave the blocked wall"),Intent->GetNumberField(TEXT("x")),30.);
        TestEqual(TEXT("Rejoin at the latest visible step"),Intent->GetNumberField(TEXT("y")),-27.);
        Leader->SetNumberField(TEXT("y"),-20);
        if(!TestTrue(*Error,WallFollow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid()))return false;
        TestEqual(TEXT("Recovery does not disable subsequent corner tracking"),Intent->GetNumberField(TEXT("y")),-27.);
    }
    {
        FACEPluginVM Follow;TestTrue(TEXT("Long follow policy loads"),Follow.Load(Script,Error));
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"follow_corners":true,"follow_name":"Cleavus Maximus","route":[{"cell":2139029505,"x":40,"y":0,"z":12}]})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"teleport_sequence":1,"position":{"cell":2139029505,"x":0,"y":0,"z":12},"route_objects":[{"id":8,"name":"Cleavus Maximus","cell":2139029505,"x":10,"y":0,"z":12,"distance":10}]})"));
        const auto Visible=Snap->GetArrayField(TEXT("route_objects"));
        auto Pos=Snap->GetObjectField(TEXT("position"));
        auto StepFollow=[&](){return TestTrue(*Error,Follow.Step(Snap,Profile,Intent,Error)&&Intent.IsValid());};
        for(int32 Obstruction=0;Obstruction<=26;++Obstruction)
        {
            Snap->SetNumberField(TEXT("time"),100+6*Obstruction);
            Snap->SetNumberField(TEXT("movement_blocked_serial"),Obstruction);
            if(!StepFollow())return false;
            TestEqual(TEXT("Watchdog retries keep Follow enabled"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
            TestFalse(TEXT("Following with a saved route never records a waypoint detour"),Intent->GetBoolField(TEXT("route_track_movement")));
        }
        Snap->SetArrayField(TEXT("route_objects"),{});
        Snap->SetNumberField(TEXT("follow_motion_target"),8);
        Snap->SetArrayField(TEXT("follow_motion"),AdapterJSON(TEXT(R"({"v":[{"cell":2139029505,"x":10,"y":8,"z":12}]})"))->GetArrayField(TEXT("v")));
        Snap->SetBoolField(TEXT("route_motion_overflow"),true);
        Snap->SetBoolField(TEXT("follow_motion_overflow"),true);
        if(!StepFollow())return false;
        TestEqual(TEXT("Losing sight preserves the first corner"),Intent->GetNumberField(TEXT("y")),0.);
        Snap->SetArrayField(TEXT("follow_motion"),{});
        Pos->SetNumberField(TEXT("x"),10);
        if(!StepFollow())return false;
        TestEqual(TEXT("Follow traverses buffered footsteps after loss of sight"),Intent->GetNumberField(TEXT("y")),8.);
        Pos->SetNumberField(TEXT("y"),8);
        if(!StepFollow())return false;
        TestEqual(TEXT("Wait only at the last known position"),Intent->GetStringField(TEXT("status")),FString(TEXT("Waiting for follow target to enter range")));
        Snap->SetArrayField(TEXT("route_objects"),Visible);
        if(!StepFollow())return false;
        TestEqual(TEXT("Reacquisition needs no manual resume"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
        Snap->SetNumberField(TEXT("teleport_sequence"),2);
        Snap->SetArrayField(TEXT("route_objects"),{});
        if(!StepFollow())return false;
        TestEqual(TEXT("Teleport discards old footsteps"),Intent->GetStringField(TEXT("status")),FString(TEXT("Waiting for follow target to enter range")));
        Snap->SetArrayField(TEXT("route_objects"),Visible);
        Snap->SetBoolField(TEXT("route_motion_overflow"),false);
        Snap->SetBoolField(TEXT("follow_motion_overflow"),false);
        // Each turn is long enough to count as a new detour point. A hunt
        // that exceeds the waypoint detour limit must still follow the leader.
        for(int32 Footstep=0;Footstep<2100;++Footstep)
        {
            const double WalkX=20+(Footstep%2)*3,WalkY=20+((Footstep/2)%2)*3;
            Visible[0]->AsObject()->SetNumberField(TEXT("x"),WalkX);
            Visible[0]->AsObject()->SetNumberField(TEXT("y"),WalkY);
            Snap->SetNumberField(TEXT("time"),300+Footstep);
            if(!StepFollow())return false;
            if(!TestEqual(TEXT("Long follow remains active"),Intent->GetStringField(TEXT("action")),FString(TEXT("move"))))return false;
            Pos->SetNumberField(TEXT("x"),WalkX);
            Pos->SetNumberField(TEXT("y"),WalkY);
        }
    }
    {
        FACEPluginVM RouteDialog;RouteDialog.Load(Script,Error);
        auto Profile=AdapterJSON(TEXT(R"({"buffing":false,"recovery":false,"combat":"off","navigation":true,"route":[{"kind":"use","legacy":true,"object_id":10,"cell":2139029505,"x":0,"y":0,"z":12},{"kind":"command","legacy":true,"cell":2139029505,"x":0,"y":0,"z":12,"command":{"op":"confirm","accept":true}},{"kind":"walk","cell":2139029505,"x":20,"y":0,"z":12}]})"));
        auto Snap=AdapterJSON(TEXT(R"({"time":100,"health":100,"max_health":100,"mana":100,"max_mana":100,"action_serial":0,"position":{"cell":2139029505,"x":0,"y":0,"z":12},"route_objects":[{"id":10,"name":"Gate","distance":1}]})"));
        TestTrue(*Error,RouteDialog.Step(Snap,Profile,Intent,Error));if(Intent)TestEqual(TEXT("Route first uses object"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
        Snap->SetBoolField(TEXT("busy"),true);Snap->SetArrayField(TEXT("confirmations"),{MakeShared<FJsonValueObject>(AdapterJSON(TEXT(R"({"type":5,"context":123})")))});
        TestTrue(*Error,RouteDialog.Step(Snap,Profile,Intent,Error));if(Intent)TestEqual(TEXT("Next NAV confirmation can unblock pending use"),Intent->GetStringField(TEXT("action")),FString(TEXT("confirm")));
        Snap->SetBoolField(TEXT("busy"),false);Snap->SetArrayField(TEXT("confirmations"),{});Snap->SetNumberField(TEXT("action_serial"),1);
        TestTrue(*Error,RouteDialog.Step(Snap,Profile,Intent,Error));TestTrue(*Error,RouteDialog.Step(Snap,Profile,Intent,Error));
        if(Intent)TestEqual(TEXT("Completed confirmation is not issued twice"),Intent->GetStringField(TEXT("action")),FString(TEXT("move")));
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEGearLootObserverTest,"ACE.Plugins.GearLootObserver",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEGearLootObserverTest::RunTest(const FString&)
{
    FString Script,Error;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    for(bool Observe: {false,true}){
        FACEPluginVM VM;if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
        auto P=AdapterJSON(TEXT(R"({"combat":"off","buffing":false,"recovery":false,"looting":true,"loot_rules":[{"action":"keep","label":"Named exception"},{"action":"skip","label":"[3] other"}]})"));
        auto S=AdapterJSON(TEXT(R"({"time":1,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"pack_slots":10,"inventory":[],"container":50,"container_is_corpse":true,"contents_ready":true,"contents":[{"id":51,"name":"Ring","object_class":4,"identified":true,"wcid":101,"count":1,"int_properties":{"218103822":786432}}]})"));
        S->SetBoolField(TEXT("gear_dry_run"),Observe);TSharedPtr<FJsonObject> Intent;
        if(!VM.Step(S,P,Intent,Error) || !Intent){AddError(TEXT("Observer run: ")+Error);return false;}
        TestEqual(TEXT("Original pickup retained"),int32(Intent->GetNumberField(TEXT("item"))),51);
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        const bool Received=Intent->TryGetArrayField(TEXT("gear_observations"),Rows);
        TestEqual(TEXT("Observation is opt in"),Received,Observe);
        if(Observe){
            if(!TestTrue(TEXT("One observation for one item"),Received && Rows->Num()==1))return false;
            const auto Row=(*Rows)[0]->AsObject();
            TestTrue(TEXT("Earlier named rule protected"),Row->GetBoolField(TEXT("protected")));
            TestEqual(TEXT("Ring classification"),Row->GetStringField(TEXT("category")),FString(TEXT("Ring")));
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTCorpseLootAttemptsTest,"ACE.Plugins.CorpseLootItemMaxAttempts",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTCorpseLootAttemptsTest::RunTest(const FString&)
{
    TArray<FString> Issues;const auto Command=ACEVTProfile::CompileCommand(TEXT("/vt opt set CorpseLootItemMaxAttempts 3"),Issues);
    if(!TestTrue(TEXT("Retail setting converted"),Command&&Issues.IsEmpty()&&Command->GetStringField(TEXT("key"))==TEXT("corpse_loot_item_max_attempts")))return false;
    FString Script,Error;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    auto P=AdapterJSON(TEXT(R"({"combat":"off","buffing":false,"recovery":false,"looting":true,"corpse_loot_item_max_attempts":2,"loot_rules":[{"action":"keep","label":"test"}]})"));
    auto S=AdapterJSON(TEXT(R"({"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"pack_slots":10,"inventory":[],"container":50,"container_is_corpse":true,"contents_ready":true,"contents":[{"id":51,"name":"First","wcid":100,"count":1},{"id":52,"name":"Second","wcid":101,"count":1}]})"));
    auto Step=[&](int32 Time,int32 Item)
    {
        S->SetNumberField(TEXT("time"),Time);TSharedPtr<FJsonObject> Intent;
        if(!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
        if(!Intent)return false;
        double Actual=0;Intent->TryGetNumberField(TEXT("item"),Actual);
        return TestEqual(TEXT("Only chosen item requested"),int32(Actual),Item)&&TestFalse(TEXT("Unconfirmed transfer produced no pickup notice"),Intent->HasField(TEXT("loot_notification")));
    };
    if(!Step(1,51)||!Step(2,0)||!Step(12,0)||!Step(13,51)||!Step(24,0)||!Step(25,52))return false;
    S->SetNumberField(TEXT("container"),0);if(!Step(26,0))return false;
    S->SetNumberField(TEXT("container"),50);
    return Step(37,0) && Step(38,51);
}

#endif
