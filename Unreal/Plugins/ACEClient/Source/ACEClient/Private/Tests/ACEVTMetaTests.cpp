#include "UObject/Package.h"
#include "Mods/ACEPluginGlobals.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Interfaces/IPluginManager.h"
#include "Serialization/JsonSerializer.h"
#include "Mods/ACEVTProfile.h"
#include "ACESession.h"
#include "Mods/ACEPluginLandscape.h"
#include "Mods/ACEPluginVM.h"
#include "Mods/ACEPluginQuests.h"
#include "Misc/ScopeExit.h"
namespace
{
using J=TSharedPtr<FJsonObject>;using V=TSharedPtr<FJsonValue>;using A=TArray<V>;
J JSONMeta(const TCHAR* Text){J O;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O);return O;}
V StrMeta(const FString& Text){return MakeShared<FJsonValueString>(Text);}
V NumMeta(double N){return MakeShared<FJsonValueNumber>(N);}
V PropsMeta(const J& Props)
{
    auto T=MakeShared<FJsonObject>();A Rows;
    for(const auto& P:Props->Values)Rows.Add(MakeShared<FJsonValueArray>(A{StrMeta(FString(P.Key)),P.Value}));
    T->SetArrayField(TEXT("columns"),{StrMeta(TEXT("k")),StrMeta(TEXT("v"))});T->SetArrayField(TEXT("rows"),Rows);return MakeShared<FJsonValueObject>(T);
}
V RuleMeta(int C,int Act,const V& CD,const V& AD,const FString& State)
{return MakeShared<FJsonValueArray>(A{NumMeta(C),NumMeta(Act),CD,AD,StrMeta(State)});}
J MetaDocument(const A& Rows)
{
    auto T=JSONMeta(TEXT(R"({"name":"CondAct","columns":["CType","AType","CData","AData","State"]})"));T->SetArrayField(TEXT("rows"),Rows);
    auto D=MakeShared<FJsonObject>();D->SetStringField(TEXT("format"),TEXT("met"));D->SetArrayField(TEXT("tables"),{MakeShared<FJsonValueObject>(T)});return D;
}
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTQuestTrackerTest,"ACE.Plugins.VirindiQuestTracker",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTQuestTrackerTest::RunTest(const FString&)
{
    auto* Host=GetTransientPackage();
    ON_SCOPE_EXIT {ACEPluginQuests::Reset(Host);};
    TGuardValue<const UObject*> Read(ACEPluginQuests::Reader,Host);
    FString Error;
    auto Apply=[&](const TCHAR* Json)
    {
        if(ACEPluginQuests::Apply(Host,JSONMeta(Json),Error))return true;
        AddError(Error);return false;
    };
    if(!Apply(TEXT(R"({"refreshing":false,"changes":[{"op":"row","key":"killtaskspectralarcherscompleted0812","solves":1,"max":-1,"ready_at":200,"once":false},{"op":"row","key":"once","solves":1,"max":1,"ready_at":0,"once":true}]})")))return false;
    // From the installed spectral archer kill-task meta.
    const FString Expr=TEXT("isrefreshingquests[]==false&&getqueststatus[killtaskspectralarcherscompleted0812]==0&&getquestktrequired[killtaskspectralarchers0812]==0");
    auto Prop=MakeShared<FJsonObject>();Prop->SetStringField(TEXT("e"),Expr);
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(Prop),StrMeta(TEXT("Eligible")),TEXT("Default"))}),Issues);
    if(!TestTrue(TEXT("Original kill-task condition compiles"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    auto Snap=JSONMeta(TEXT(R"({"time":10,"meta_unix_time":150,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[]})"));
    FString Script;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)||!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("UCM evaluates real kill-task condition"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Eligible")));
    auto Check=[&](const TCHAR* Op,const TCHAR* Key,double Now,double Wanted)
    {
        double Got=-1;
        TestTrue(Op,ACEPluginQuests::Query(Op,Key,Now,Got)&&Got==Wanted);
    };
    Check(TEXT("getqueststatus"),TEXT("ONCE"),300,0);
    Check(TEXT("getqueststatus"),TEXT("killtaskspectralarcherscompleted0812"),200,1);
    Check(TEXT("getqueststatus"),TEXT("missing"),300,1);
    if(!Apply(TEXT(R"({"refreshing":true,"changes":[{"op":"begin"},{"op":"row","key":"newkilltask","solves":3,"max":15,"ready_at":0,"once":false}]})")))return false;
    Check(TEXT("isrefreshingquests"),TEXT(""),0,1);Check(TEXT("getquestktprogress"),TEXT("NewKillTask"),0,3);
    Check(TEXT("getquestktrequired"),TEXT("newkilltask"),0,15);Check(TEXT("testquestflag"),TEXT("once"),0,0);
    if(!Apply(TEXT(R"({"refreshing":false,"changes":[{"op":"rollback"}]})")))return false;
    Check(TEXT("testquestflag"),TEXT("once"),0,1);Check(TEXT("testquestflag"),TEXT("newkilltask"),0,0);
    if(!Apply(TEXT(R"({"refreshing":false,"changes":[{"op":"clear"}]})")))return false;
    Check(TEXT("testquestflag"),TEXT("once"),0,0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTPersistentVariableTest,"ACE.Plugins.VirindiPersistentVariables",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTPersistentVariableTest::RunTest(const FString&)
{
    auto Expression=[](const TCHAR* Text){auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Text);return PropsMeta(Props);};
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(26,7,Expression(TEXT("testpvar[coloLeader]==true&&coordinategetz[getpvar[home]]==1")),Expression(TEXT("setpvar[paragonId,122];@paragonId=@paragonId+1;clearpvar[coloLeader]")),TEXT("Default")),
        RuleMeta(26,1,Expression(TEXT("getpvar[paragonId]==123&&testpvar[coloLeader]==false")),StrMeta(TEXT("CharacterUpdated")),TEXT("Default"))
    }),Issues);
    if(!TestTrue(TEXT("ColoQuick and BulbOfMorningsFellow variable expressions compile"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("recovery"),false);
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"ucm_pvars":{"coloLeader":"Reawakener","other":42,"home":{"ns":2,"ew":-3,"z":1}},"inventory":[]})"));
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    bool Saved=false;
    for(int32 i=0;i<4;++i)
    {
        Snap->SetNumberField(TEXT("time"),100+i);
        if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if(Intent&&Intent->TryGetArrayField(TEXT("ucm_pvar_rows"),Rows))
        {
            auto Vars=MakeShared<FJsonObject>(*Snap->GetObjectField(TEXT("ucm_pvars")));
            for(const auto& Row:*Rows)
            {
                auto Entry=Row->AsObject();const auto Key=Entry->GetStringField(TEXT("key"));
                if(Entry->GetBoolField(TEXT("remove")))Vars->RemoveField(Key);
                else Vars->SetField(Key,Entry->TryGetField(TEXT("value")));
            }
            TestFalse(TEXT("Cleared leader removed"),Vars->HasField(TEXT("coloLeader")));
            TestEqual(TEXT("Unrelated character variable retained"),Vars->GetNumberField(TEXT("other")),42.);
            Snap->SetObjectField(TEXT("ucm_pvars"),Vars);Saved=true;
        }
    }
    TestTrue(TEXT("UCM published the character state write"),Saved);
    return TestTrue(TEXT("Later callback sees the committed setting"),Intent&&Intent->GetStringField(TEXT("meta_state"))==TEXT("CharacterUpdated"));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTCounterWireTest,"ACE.Plugins.CounterSelfTellWireToMeta",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTCounterWireTest::RunTest(const FString&)
{
    FACESession Session;Session.PlayerGuid=0x50000001;
    const FString Body=TEXT("Counter: Total Item Count: 37");int32 Serial=0;
    TArray<TSharedPtr<FJsonValue>> Events;
    Session.OnChatMessage.AddLambda([&](const FString& Text,const FString& Sender,int32 Type)
    {
        auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("serial"),++Serial);
        Row->SetStringField(TEXT("text"),Session.FormatMetaTell(Text,Sender));Row->SetNumberField(TEXT("color"),Type);
        Events.Add(MakeShared<FJsonValueObject>(Row));
    });
    auto Deliver=[&](uint32 From,uint32 To,const TCHAR* Name)
    {
        FACEBinaryWriter W;W.WriteString16L(Body);W.WriteString16L(Name);W.WriteUInt32(From);W.WriteUInt32(To);
        W.WriteUInt32(ACEChatMessageType::Tell);W.WriteUInt32(0);FACEBinaryReader R(W.GetData());Session.HandleTell(R);
    };
    auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("p"),TEXT(R"(You think, \"Counter: Total Item Count: (?<itemCount>\d+)\")"));Props->SetStringField(TEXT("c"),TEXT(""));
    auto Expr=MakeShared<FJsonObject>();Expr->SetStringField(TEXT("e"),TEXT("getvar[capturegroup_itemCount]==`37`"));
    TArray<FString> Issues;auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(28,1,PropsMeta(Props),StrMeta(TEXT("Captured")),TEXT("Default")),
        RuleMeta(26,1,PropsMeta(Expr),StrMeta(TEXT("Done")),TEXT("Captured"))
    }),Issues);
    if(!TestTrue(TEXT("Retail AugTurnInAuto regex compiles"),Profile&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    FString Script,Error;FACEPluginVM VM;J Intent;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    auto Snap=JSONMeta(TEXT(R"({"time":1,"player":1342177281,"health":100,"max_health":100,"mana":100,"max_mana":100,"chat_serial":0,"inventory":[]})"));
    auto Step=[&](int32 Time){Snap->SetNumberField(TEXT("time"),Time);Snap->SetNumberField(TEXT("chat_serial"),Serial);Snap->SetArrayField(TEXT("chat_events"),Events);return VM.Step(Snap,Profile,Intent,Error);};
    if(!Step(1)){AddError(Error);return false;}
    Deliver(0x50000002,Session.PlayerGuid,TEXT("Identical Display Name"));
    Deliver(Session.PlayerGuid,0x50000002,TEXT("Identical Display Name"));
    if(!Step(2)){AddError(Error);return false;}
    TestEqual(TEXT("Non-self sender or recipient cannot match"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Default")));
    Deliver(Session.PlayerGuid,Session.PlayerGuid,TEXT("Identical Display Name"));
    if(!TestTrue(TEXT("Three synthetic tell packets decoded"),Events.Num()==3))return false;
    TestEqual(TEXT("Exact self-tell rendering"),Events.Last()->AsObject()->GetStringField(TEXT("text")),FString(TEXT("You think, \"Counter: Total Item Count: 37\"")));
    for(int32 Time=3;Time<=5;++Time)if(!Step(Time)){AddError(Error);return false;}
    return TestEqual(TEXT("Retail named capture drives next meta state"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTRetailGetRegexMatchTest,"ACE.Plugins.VirindiGetRegexMatch",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTRetailGetRegexMatchTest::RunTest(const FString&)
{
    auto Expr=[](const TCHAR* Text){auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Text);return PropsMeta(Props);};
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[capturegroup_opttext,`set attackdistance 32`]")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("$capturegroup_opttext!=0&&getregexmatch[$capturegroup_opttext,`attackdistance`]!=0")),StrMeta(TEXT("Matched")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("getregexmatch[`Harmonic Blade`,`(Harm)(onic)`]==`Harmonic`&&getregexmatch[`harmonic`,`Harmonic`]==0&&getregexmatch[`ab`,`^$`]==0&&getregexmatch[`ab`,`^a{0}`]==``&&$capturegroup_opttext==`set attackdistance 32`")),StrMeta(TEXT("Filter")),TEXT("Matched")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[capturegroup_lootitem,`^Harmonic`]")),TEXT("Filter")),
        RuleMeta(26,1,Expr(TEXT("listcount[listfilter[wobjectfindallinventory[],`getregexmatch[wobjectgetname[$1],Harmonic]`]]==1&&listcount[listfilter[wobjectfindallinventory[],`getregexmatch[wobjectgetname[$1],getvar[capturegroup_lootitem]]`]]==1")),StrMeta(TEXT("Verified")),TEXT("Filter"))
    }),Issues);
    if(!TestTrue(TEXT("Real IBCMILT expression compiles"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[{"id":8,"name":"Harmonic Blade","object_class":1},{"id":9,"name":"Iron Blade","object_class":1}]})"));
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    for(int32 I=0;I<8;++I){Snap->SetNumberField(TEXT("time"),100+I);if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}}
    return TestTrue(TEXT("Whole and empty matches retain their text, preserve capture variables, and allow numeric comparisons"),Intent&&Intent->GetStringField(TEXT("meta_state"))==TEXT("Verified"));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTT10ExpressionLimitsTest,"ACE.Plugins.VirindiT10ExpressionLimits",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTT10ExpressionLimitsTest::RunTest(const FString&)
{
    // Exact programs from t10_fr~1.met, lines 5821 (Q_DECIDE) and 5725 (Q_BACKOFF).
    const TCHAR* Decide=
        TEXT(R"t10($qn1=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo1&&((getquestktrequired[butcherouseaterkillcount]>0&&getquestktprogress[butcherouseaterkillcount]>=getquestktrequired[butcherouseaterkillcount])||(getquestktrequired[darkspirephyntosswarmkillcount]>0&&getquestktprogress[darkspirephyntosswarmkillcount]>=getquestktrequired[darkspirephyntosswarmkillcount])||(getquestktrequired[invasivehellfiresiraluunkillcount]>0&&getquestktprogress[invasivehellfiresiraluunkillcount]>=getquestktrequired[invasivehellfiresiraluunkillcount])||(getquestktrequired[taintedtaintedzefirkillcount]>0&&getquestktprogress[taintedtaintedzefirkillcount]>=getquestktrequired[taintedtaintedzefirkillcount])||(getqueststatus[t10inlandhunter]==1&&testquestflag[butcherouseaterkillcount]==0&&testquestflag[darkspirephyntosswarmkillcount]==0&&testquestflag[invasivehellfiresiraluunkillcount]==0&&testquestflag[taintedtaintedzefirkillcount]==0))),1,0];)t10")
        TEXT(R"t10($qn2=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo2&&((getquestktrequired[corruptedsurfspraykillcount]>0&&getquestktprogress[corruptedsurfspraykillcount]>=getquestktrequired[corruptedsurfspraykillcount])||(getquestktrequired[taintedseamistkillcount]>0&&getquestktprogress[taintedseamistkillcount]>=getquestktrequired[taintedseamistkillcount])||(getquestktrequired[coralspiresleechkillcount]>0&&getquestktprogress[coralspiresleechkillcount]>=getquestktrequired[coralspiresleechkillcount])||(getquestktrequired[dreadniffiskillcount]>0&&getquestktprogress[dreadniffiskillcount]>=getquestktrequired[dreadniffiskillcount])||(getqueststatus[t10waterhunter]==1&&testquestflag[corruptedsurfspraykillcount]==0&&testquestflag[taintedseamistkillcount]==0&&testquestflag[coralspiresleechkillcount]==0&&testquestflag[dreadniffiskillcount]==0))),1,0];)t10")
        TEXT(R"t10($qn3=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo3&&((getquestktrequired[inspidshallowssharkkillcount]>0&&getquestktprogress[inspidshallowssharkkillcount]>=getquestktrequired[inspidshallowssharkkillcount])||(getquestktrequired[tyrantdarkspiregolemkillcount]>0&&getquestktprogress[tyrantdarkspiregolemkillcount]>=getquestktrequired[tyrantdarkspiregolemkillcount])||(getquestktrequired[hellfirechittickkillcount]>0&&getquestktprogress[hellfirechittickkillcount]>=getquestktrequired[hellfirechittickkillcount])||(getquestktrequired[tainteddarkspiremoarsmankillcount]>0&&getquestktprogress[tainteddarkspiremoarsmankillcount]>=getquestktrequired[tainteddarkspiremoarsmankillcount])||(getqueststatus[t10beachhunter]==1&&testquestflag[inspidshallowssharkkillcount]==0&&testquestflag[tyrantdarkspiregolemkillcount]==0&&testquestflag[hellfirechittickkillcount]==0&&testquestflag[tainteddarkspiremoarsmankillcount]==0))),1,0];)t10")
        TEXT(R"t10($qn4=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo4&&(getqueststatus[bloodweedcollectionwait]==1&&getitemcountininventorybyname[`Bloodweed`]>=20)),1,0];)t10")
        TEXT(R"t10($qn5=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo5&&(getqueststatus[bloodweedcollectionwait]==1&&getqueststatus[bloodweedcollectionstart]==1&&((getqueststatus[bloodweedcollectionwait]==1&&getitemcountininventorybyname[`Bloodweed`]>=20))==0)),1,0];)t10")
        TEXT(R"t10($qn6=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo6&&(getqueststatus[killtaskemphandlerwait]==1&&(getquestktprogress[killtaskemphandler]>=250||testquestflag[killtaskemphandler]==0))),1,0];)t10")
        TEXT(R"t10($qn7=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo7&&(getqueststatus[darkspireorecollectionwait]==1&&getitemcountininventorybyname[`Darkspire Ore`]>=20)),1,0];)t10")
        TEXT(R"t10($qn8=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo8&&(getqueststatus[darkspireorecollectionwait]==1&&getqueststatus[darkspireorecollectionstart]==1&&((getqueststatus[darkspireorecollectionwait]==1&&getitemcountininventorybyname[`Darkspire Ore`]>=20))==0)),1,0];)t10")
        TEXT(R"t10($qn9=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo9&&getitemcountininventorybyname[`Amalgamation Finger`]>=1),1,0];)t10")
        TEXT(R"t10($qn10=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo10&&(getqueststatus[banderlingfangcollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Banderling Fang`]>=20)),1,0];)t10")
        TEXT(R"t10($qn11=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo11&&(getqueststatus[banderlingfangcollectionwait]==1&&getqueststatus[banderlingfangcollectionstart]==1&&((getqueststatus[banderlingfangcollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Banderling Fang`]>=20))==0)),1,0];)t10")
        TEXT(R"t10($qn12=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo12&&(getqueststatus[moarspinecollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Moar Spine`]>=20)),1,0];)t10")
        TEXT(R"t10($qn13=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo13&&(getqueststatus[moarspinecollectionwait]==1&&getqueststatus[moarspinecollectionstart]==1&&((getqueststatus[moarspinecollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Moar Spine`]>=20))==0)),1,0];)t10")
        TEXT(R"t10($qn14=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo14&&(getqueststatus[heartleafturninwait]==1&&getitemcountininventorybyname[`Heartleaf of Thaelaryn`]>=10)),1,0];)t10")
        TEXT(R"t10($qn15=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo15&&(getqueststatus[heartleafturninwait]==1&&testquestflag[heartleafcollectionstarted]==0&&(getitemcountininventorybyname[`Heartleaf of Thaelaryn`]>=10)==0)),1,0];)t10")
        TEXT(R"t10($qn16=iif[(stopwatchelapsedseconds[$qSwG]>=$qbo16&&getitemcountininventorybyname[`Corrupted Key`]>=1),1,0])t10");
    const TCHAR* Backoff=
        TEXT(R"t10($qs1=iif[$qn1==1&&((getquestktrequired[butcherouseaterkillcount]>0&&getquestktprogress[butcherouseaterkillcount]>=getquestktrequired[butcherouseaterkillcount])||(getquestktrequired[darkspirephyntosswarmkillcount]>0&&getquestktprogress[darkspirephyntosswarmkillcount]>=getquestktrequired[darkspirephyntosswarmkillcount])||(getquestktrequired[invasivehellfiresiraluunkillcount]>0&&getquestktprogress[invasivehellfiresiraluunkillcount]>=getquestktrequired[invasivehellfiresiraluunkillcount])||(getquestktrequired[taintedtaintedzefirkillcount]>0&&getquestktprogress[taintedtaintedzefirkillcount]>=getquestktrequired[taintedtaintedzefirkillcount])||(getqueststatus[t10inlandhunter]==1&&testquestflag[butcherouseaterkillcount]==0&&testquestflag[darkspirephyntosswarmkillcount]==0&&testquestflag[invasivehellfiresiraluunkillcount]==0&&testquestflag[taintedtaintedzefirkillcount]==0)),1,0];)t10")
        TEXT(R"t10($qs2=iif[$qn2==1&&((getquestktrequired[corruptedsurfspraykillcount]>0&&getquestktprogress[corruptedsurfspraykillcount]>=getquestktrequired[corruptedsurfspraykillcount])||(getquestktrequired[taintedseamistkillcount]>0&&getquestktprogress[taintedseamistkillcount]>=getquestktrequired[taintedseamistkillcount])||(getquestktrequired[coralspiresleechkillcount]>0&&getquestktprogress[coralspiresleechkillcount]>=getquestktrequired[coralspiresleechkillcount])||(getquestktrequired[dreadniffiskillcount]>0&&getquestktprogress[dreadniffiskillcount]>=getquestktrequired[dreadniffiskillcount])||(getqueststatus[t10waterhunter]==1&&testquestflag[corruptedsurfspraykillcount]==0&&testquestflag[taintedseamistkillcount]==0&&testquestflag[coralspiresleechkillcount]==0&&testquestflag[dreadniffiskillcount]==0)),1,0];)t10")
        TEXT(R"t10($qs3=iif[$qn3==1&&((getquestktrequired[inspidshallowssharkkillcount]>0&&getquestktprogress[inspidshallowssharkkillcount]>=getquestktrequired[inspidshallowssharkkillcount])||(getquestktrequired[tyrantdarkspiregolemkillcount]>0&&getquestktprogress[tyrantdarkspiregolemkillcount]>=getquestktrequired[tyrantdarkspiregolemkillcount])||(getquestktrequired[hellfirechittickkillcount]>0&&getquestktprogress[hellfirechittickkillcount]>=getquestktrequired[hellfirechittickkillcount])||(getquestktrequired[tainteddarkspiremoarsmankillcount]>0&&getquestktprogress[tainteddarkspiremoarsmankillcount]>=getquestktrequired[tainteddarkspiremoarsmankillcount])||(getqueststatus[t10beachhunter]==1&&testquestflag[inspidshallowssharkkillcount]==0&&testquestflag[tyrantdarkspiregolemkillcount]==0&&testquestflag[hellfirechittickkillcount]==0&&testquestflag[tainteddarkspiremoarsmankillcount]==0)),1,0];)t10")
        TEXT(R"t10($qs4=iif[$qn4==1&&(getqueststatus[bloodweedcollectionwait]==1&&getitemcountininventorybyname[`Bloodweed`]>=20),1,0];)t10")
        TEXT(R"t10($qs5=iif[$qn5==1&&(getqueststatus[bloodweedcollectionwait]==1&&getqueststatus[bloodweedcollectionstart]==1&&((getqueststatus[bloodweedcollectionwait]==1&&getitemcountininventorybyname[`Bloodweed`]>=20))==0),1,0];)t10")
        TEXT(R"t10($qs6=iif[$qn6==1&&(getqueststatus[killtaskemphandlerwait]==1&&(getquestktprogress[killtaskemphandler]>=250||testquestflag[killtaskemphandler]==0)),1,0];)t10")
        TEXT(R"t10($qs7=iif[$qn7==1&&(getqueststatus[darkspireorecollectionwait]==1&&getitemcountininventorybyname[`Darkspire Ore`]>=20),1,0];)t10")
        TEXT(R"t10($qs8=iif[$qn8==1&&(getqueststatus[darkspireorecollectionwait]==1&&getqueststatus[darkspireorecollectionstart]==1&&((getqueststatus[darkspireorecollectionwait]==1&&getitemcountininventorybyname[`Darkspire Ore`]>=20))==0),1,0];)t10")
        TEXT(R"t10($qs9=iif[$qn9==1&&getitemcountininventorybyname[`Amalgamation Finger`]>=1,1,0];)t10")
        TEXT(R"t10($qs10=iif[$qn10==1&&(getqueststatus[banderlingfangcollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Banderling Fang`]>=20),1,0];)t10")
        TEXT(R"t10($qs11=iif[$qn11==1&&(getqueststatus[banderlingfangcollectionwait]==1&&getqueststatus[banderlingfangcollectionstart]==1&&((getqueststatus[banderlingfangcollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Banderling Fang`]>=20))==0),1,0];)t10")
        TEXT(R"t10($qs12=iif[$qn12==1&&(getqueststatus[moarspinecollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Moar Spine`]>=20),1,0];)t10")
        TEXT(R"t10($qs13=iif[$qn13==1&&(getqueststatus[moarspinecollectionwait]==1&&getqueststatus[moarspinecollectionstart]==1&&((getqueststatus[moarspinecollectionwait]==1&&getitemcountininventorybyname[`Thaelaryn Moar Spine`]>=20))==0),1,0];)t10")
        TEXT(R"t10($qs14=iif[$qn14==1&&(getqueststatus[heartleafturninwait]==1&&getitemcountininventorybyname[`Heartleaf of Thaelaryn`]>=10),1,0];)t10")
        TEXT(R"t10($qs15=iif[$qn15==1&&(getqueststatus[heartleafturninwait]==1&&testquestflag[heartleafcollectionstarted]==0&&(getitemcountininventorybyname[`Heartleaf of Thaelaryn`]>=10)==0),1,0];)t10")
        TEXT(R"t10($qs16=iif[$qn16==1&&getitemcountininventorybyname[`Corrupted Key`]>=1,1,0])t10");
    auto Expr=[](const FString& Text){auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Text);return PropsMeta(Props);};
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[qSwG,stopwatchcreate[]]")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(Decide),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("$qn16==1")),StrMeta(TEXT("Q_BACKOFF")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(Backoff),TEXT("Q_BACKOFF")),
        RuleMeta(26,1,Expr(TEXT("$qs16==1")),StrMeta(TEXT("Passed")),TEXT("Q_BACKOFF"))
    }),Issues);
    if(!TestTrue(TEXT("Both original long programs import"),Profile&&Issues.Num()==0))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    auto* Host=GetTransientPackage();ON_SCOPE_EXIT {ACEPluginQuests::Reset(Host);};
    TGuardValue<const UObject*> Read(ACEPluginQuests::Reader,Host);FString Error;
    if(!ACEPluginQuests::Apply(Host,JSONMeta(TEXT(R"({"refreshing":false,"changes":[{"op":"clear"}]})")),Error)){AddError(Error);return false;}
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[{"id":55,"name":"Corrupted Key","count":1}]})"));
    FString Script;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    for(int32 I=0;I<8;++I){Snap->SetNumberField(TEXT("time"),100+I);if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}}
    if(!TestTrue(TEXT("The sixteenth assignment of both programs executes under normal VM limits"),Intent&&Intent->GetStringField(TEXT("meta_state"))==TEXT("Passed")))return false;
    auto Rejected=[&](const FString& Input)
    {
        TArray<FString> Problems;
        ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),Expr(Input),TEXT("Default"))}),Problems);
        return !Problems.IsEmpty();
    };
    TestTrue(TEXT("Unmatched closing brace in the retail source remains a parse issue"),Rejected(TEXT(R"t10(ifthen[testvar[swDmg],`$swDmg=stopwatchcreate[]&&stopwatchstart[$swDmg]`,`$swDmg=stopwatchcreate[]`]})t10")));
    FString Statement,Program;
    for(int32 I=0;I<260;++I)Statement+=TEXT("1+");
    Statement+=TEXT("1");
    for(int32 I=0;I<1025;++I)Program+=TEXT("1;");
    TestTrue(TEXT("Single-statement bound is retained"),Rejected(Statement));
    TestTrue(TEXT("Aggregate program bound is enforced"),Rejected(Program));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMagLootTest,"ACE.Plugins.VirindiMagLoot",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMagLootTest::RunTest(const FString&)
{
    FString Script;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    const auto Check=[&](const FString& Command,int32 Open,int32 Expected)
    {
        TArray<FString> Issues;
        auto Profile=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,2,NumMeta(0),StrMeta(Command),TEXT("Default"))}),Issues);
        if(!TestTrue(TEXT("Imported /mt loot command compiles"),Profile&&Issues.IsEmpty()))return false;
        Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
        auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[{"id":99,"name":"Blank Augmentation Gem","count":1}],"contents":[{"id":2,"name":"Cracked Blank Augmentation Gem","count":1},{"id":3,"name":"BLANK AUGMENTATION GEM","count":4}]})"));
        Snap->SetNumberField(TEXT("container"),Open);J Intent;FString Error;FACEPluginVM VM;
        if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
        int32 Item=0;
        for(int32 I=0;I<3;++I)
        {
            Snap->SetNumberField(TEXT("time"),100+I);
            if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}
            FString Action;
            if(Intent&&Intent->TryGetStringField(TEXT("action"),Action)&&Action==TEXT("loot"))
            {
                Item=int32(Intent->GetNumberField(TEXT("item")));
                TestEqual(TEXT("Named pickup bound to originating container"),Intent->GetNumberField(TEXT("meta_loot_container")),double(Open));
                if(Item==3)TestEqual(TEXT("Whole selected stack planned"),Intent->GetNumberField(TEXT("amount")),4.);
            }
        }
        return TestEqual(TEXT("Only a matching direct container item is picked up"),Item,Expected);
    };
    return Check(TEXT("/mt loot Blank Augmentation Gem"),20,3)&&Check(TEXT("/mt lootp Blank Augmentation Gem"),20,3)
        &&Check(TEXT("/mt lootp Cracked"),20,2)&&Check(TEXT("/mt loot Cracked"),20,0)
        &&Check(TEXT("/mt loot Blank Augmentation Gem"),0,0);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMagDropTest,"ACE.Plugins.VirindiMagDrop",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMagDropTest::RunTest(const FString&)
{
    FString Script;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    const auto Check=[&](const FString& Command,int32 Expected)
    {
        TArray<FString> Issues;
        auto Profile=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,2,NumMeta(0),StrMeta(Command),TEXT("Default"))}),Issues);
        if(!TestTrue(TEXT("Imported named drop compiles"),Profile&&Issues.IsEmpty()))return false;
        Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
        auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"contents":[{"id":99,"name":"The Temple of Enlightenment"}],"inventory":[{"id":2,"name":"Copy of The Temple of Enlightenment","wcid":50,"count":1},{"id":3,"name":"THE TEMPLE OF ENLIGHTENMENT","wcid":51,"count":4}]})"));
        FString Error;J Intent;FACEPluginVM VM;
        if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
        int32 Item=0;
        for(int32 I=0;I<3;++I)
        {
            Snap->SetNumberField(TEXT("time"),100+I);if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}
            FString Action;
            if(Intent&&Intent->TryGetStringField(TEXT("action"),Action)&&Action==TEXT("drop_named"))
            {
                Item=int32(Intent->GetNumberField(TEXT("item")));
                if(Item==3)TestEqual(TEXT("Entire original stack must remain available"),Intent->GetNumberField(TEXT("expected_count")),4.);
            }
        }
        return TestEqual(TEXT("Only expected inventory object selected"),Item,Expected);
    };
    return Check(TEXT("/mt drop The Temple of Enlightenment"),3)&&Check(TEXT("/mt dropp The Temple of Enlightenment"),3)
        &&Check(TEXT("/mt dropp Copy"),2)&&Check(TEXT("/mt drop Copy"),0)&&Check(TEXT("/mt drop Missing"),0);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTGlobalExpressionsTest,"ACE.Plugins.VirindiGlobalExpressions",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTGlobalExpressionsTest::RunTest(const FString&)
{
    const FString Root=FPaths::ProjectSavedDir()/TEXT("Automation/UBGlobalExpressions")/FGuid::NewGuid().ToString();
    ON_SCOPE_EXIT {IFileManager::Get().DeleteDirectory(*Root,false,true);};
    FString Error;
    auto Request=[&](const TCHAR* Server,const TCHAR* Json,TSharedPtr<FJsonObject>& Reply)
    {
        Reply=MakeShared<FJsonObject>();
        return ACEPluginGlobals::Request(Root,TEXT("utilitybelt"),Server,JSONMeta(Json),Reply,Error);
    };
    TSharedPtr<FJsonObject> Reply;
    if(!Request(TEXT("Server A"),TEXT(R"({"operation":"set","name":"ACCT2_LAST_CHAR","value":"Other Character"})"),Reply)){AddError(Error);return false;}
    auto Expr=[](const TCHAR* Text){auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Text);return PropsMeta(Props);};
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(26,1,Expr(TEXT("getgvar[ACCT2_LAST_CHAR]==`Other Character`")),StrMeta(TEXT("Shared")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("&ACCT2_LAST_CHAR=`Reawakener`;setgvar[Alts,listcreate[`a`]];&Mobs=dictcreate[Key,1];&Flags=6;$nested=dictcreate[Inner,dictcreate[Mask,6]]")),TEXT("Shared")),
        RuleMeta(26,1,Expr(TEXT("testgvar[ACCT2_LAST_CHAR]==1&&&ACCT2_LAST_CHAR==`Reawakener`")),StrMeta(TEXT("UpdateList")),TEXT("Shared")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("listadd[getgvar[Alts],`b`];dictadditem[&Mobs,Key,&Mobs{Key}+1]")),TEXT("UpdateList")),
        RuleMeta(26,1,Expr(TEXT("listcount[getgvar[Alts]]==2&&dictgetitem[&Mobs,Key]==2&&(&Flags&3)==2&&($nested{Inner}{Mask}|1)==7&&$nested{Missing}==0&&1+3&1==2&&1|2<<2==9&&8>>1^3==7&&(-8>>1)==-4&&listcreate[4,5,6]{-2:}{0}==5&&`A\U0001F600Z`{1:3}==`\U0001F600`&&`A\U0001F600Z`{1:2}==`\uFFFD`&&`A\U0001F600Z`{-1:}==Z")),StrMeta(TEXT("Done")),TEXT("UpdateList"))
    }),Issues);
    if(!TestTrue(TEXT("Retail account handoff and global shorthand compile"),Profile&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[]})"));
    J Intent;FString Script;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    ACEPluginGlobals::FPolicyContext Context{Root,TEXT("Server A"),0,TEXT("utilitybelt")};
    TGuardValue<ACEPluginGlobals::FPolicyContext*> Bind(ACEPluginGlobals::PolicyContext,&Context);
    for(int32 I=0;I<10;++I){Context.Calls=0;Snap->SetNumberField(TEXT("time"),100+I);if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}}
    if(!TestTrue(TEXT("UCM reads and updates the shared variables"),Intent&&Intent->GetStringField(TEXT("meta_state"))==TEXT("Done")))return false;
    if(!Request(TEXT("Server A"),TEXT(R"({"operation":"read"})"),Reply)){AddError(Error);return false;}
    auto Data=Reply->GetObjectField(TEXT("data"));
    TestEqual(TEXT("Companion service observes value written by UCM"),Data->GetStringField(TEXT("ACCT2_LAST_CHAR")),FString(TEXT("Reawakener")));
    const TSharedPtr<FJsonObject>* List=nullptr;const TArray<TSharedPtr<FJsonValue>>* Tokens=nullptr;
    if(!TestTrue(TEXT("Global list stored in companion graph format"),Data->TryGetObjectField(TEXT("Alts"),List)&&(*List)->TryGetArrayField(TEXT("tokens"),Tokens)))return false;
    TestEqual(TEXT("Companion graph format receives list edit"),Tokens->Num(),3);
    if(!Request(TEXT("Server B"),TEXT(R"({"operation":"read"})"),Reply)){AddError(Error);return false;}
    return TestFalse(TEXT("Other server is isolated"),Reply->GetObjectField(TEXT("data"))->HasField(TEXT("ACCT2_LAST_CHAR")));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTRetailSettingExpressionTest,"ACE.Plugins.VirindiSettingExpressions",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTRetailSettingExpressionTest::RunTest(const FString&)
{
    auto Expression=[](const TCHAR* Text){auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Text);return PropsMeta(Props);};
    // BlessedCaveFarm reads LootOnlyRareCorpses; BulbOfMorningsFellow switches the navigation radius.
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expression(TEXT("$lootRares=vtgetsetting[LootOnlyRareCorpses];vtsetsetting[NavCloseStopRange,`0.00625`];vtsetsetting[EnableBuffing,`1`]")),TEXT("Default")),
        RuleMeta(26,1,Expression(TEXT("$lootRares==1&&vtgetsetting[NavCloseStopRange]==0.00625&&vtgetsetting[EnableBuffing]==1")),StrMeta(TEXT("OverridesApplied")),TEXT("Default")),
        RuleMeta(26,1,Expression(TEXT("vtgetsetting[NavCloseStopRange]==0.0125&&vtgetsetting[EnableBuffing]==1")),StrMeta(TEXT("ExternalChange")),TEXT("OverridesApplied"))
    }),Issues);
    if(!TestTrue(TEXT("Retail setting expressions compile in original meta syntax"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetBoolField(TEXT("loot_only_rare"),true);Profile->SetBoolField(TEXT("buffing"),false);
    Profile->SetNumberField(TEXT("waypoint_radius"),.8);Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("recovery"),false);
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[]})"));
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    for(int32 i=0;i<3;++i){Snap->SetNumberField(TEXT("time"),100+i);if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}}
    TestEqual(TEXT("A get sees immediate meta overrides in retail distance units"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("OverridesApplied")));
    Profile->SetNumberField(TEXT("waypoint_radius"),3);Profile->SetNumberField(TEXT("loot_revision"),1);
    Snap->SetNumberField(TEXT("time"),104);
    if(!VM.Step(Snap,Profile,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("An external edit supersedes its override while unrelated overrides survive"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("ExternalChange")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaViewTest,"ACE.Plugins.VirindiMetaViews",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaViewTest::RunTest(const FString&)
{
    // CreateView layout from the retail LootChest.met file.
    const FString Xml=TEXT(R"(<view width="80" height="40" title="Select Chest"><control type="layout"><control type="button" name="Buff" left="5" top="5" width="70" height="30" text="Select Chest" setstate="SelectChest" actionexpr="" /></control></view>)");
    auto Props=JSONMeta(TEXT(R"({"n":"chest"})"));auto Blob=MakeShared<FJsonObject>();Blob->SetStringField(TEXT("blob"),Xml);Props->SetObjectField(TEXT("x"),Blob);
    TArray<FString> Issues;
    auto P=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,13,NumMeta(0),PropsMeta(Props),TEXT("Default")),
        RuleMeta(6,14,NumMeta(5),StrMeta(TEXT("chest")),TEXT("SelectChest"))}),Issues);
    TestTrue(TEXT("Retail CreateView XML and DestroyView convert without gaps"),Issues.IsEmpty());
    if(!P||!Issues.IsEmpty())return false;
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    FString Script,Error;J I;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(S,P,I,Error)){AddError(Error);return false;}
    const A* Views=nullptr;
    if(!I||!I->TryGetArrayField(TEXT("meta_views"),Views)||Views->Num()!=1){AddError(TEXT("Expected one created view"));return false;}
    TestEqual(TEXT("Retail panel title"),(*Views)[0]->AsObject()->GetStringField(TEXT("title")),FString(TEXT("Select Chest")));
    auto Event=JSONMeta(TEXT(R"({"type":"meta_view_click","view":"chest","control":"Buff"})"));
    S->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Event)});S->SetNumberField(TEXT("time"),101);
    if(!VM.Step(S,P,I,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Retail button changes state"),I->GetStringField(TEXT("meta_state")),FString(TEXT("SelectChest")));
    S->SetArrayField(TEXT("events"),{});S->SetNumberField(TEXT("time"),111);
    if(!VM.Step(S,P,I,Error)){AddError(Error);return false;}
    TestTrue(TEXT("DestroyView publishes empty registry"),I&&I->TryGetArrayField(TEXT("meta_views"),Views)&&Views->IsEmpty());
    // The Buff button in IBCMILT.met chooses local speech or fellowship chat
    // using a session variable. Exercise the original expression against its adapter.
    {
        const FString Command=TEXT("chatbox[iif[$remote_fellow,`/f `,``]+`#action buff`]");
        Blob->SetStringField(TEXT("blob"),Xml.Replace(TEXT("actionexpr=\"\""),*(TEXT("actionexpr=\"")+Command+TEXT("\""))));
        Issues.Reset();
        auto CP=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,13,NumMeta(0),PropsMeta(Props),TEXT("Default"))}),Issues);
        CP->SetStringField(TEXT("combat"),TEXT("off"));CP->SetBoolField(TEXT("buffing"),false);CP->SetBoolField(TEXT("recovery"),false);
        TestTrue(TEXT("IBCMILT chatbox control compiles"),Issues.IsEmpty());
        for(const bool Fellowship:{false,true})
        {
            auto CS=MakeShared<FJsonObject>(*S);
            CS->SetNumberField(TEXT("time"),100);CS->SetArrayField(TEXT("events"),{});
            auto Chosen=MakeShared<FJsonObject>(*CP);
            auto Rules=Chosen->GetArrayField(TEXT("vt_meta"));
            if(Fellowship)
            {
                auto Init=JSONMeta(TEXT(R"({"state":"Default","condition":{"type":1},"action":{"type":7,"expression":{"op":"call","name":"setvar","args":[{"op":"literal","value":"remote_fellow"},{"op":"literal","value":1}]}}})"));
                Rules.Insert(MakeShared<FJsonValueObject>(Init),0);Chosen->SetArrayField(TEXT("vt_meta"),Rules);
            }
            FACEPluginVM CVM;if(!CVM.Load(Script,Error)||!CVM.Step(CS,Chosen,I,Error)){AddError(Error);return false;}
            CS->SetNumberField(TEXT("time"),101);CS->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Event)});
            if(!CVM.Step(CS,Chosen,I,Error)){AddError(Error);return false;}
            TestTrue(TEXT("Button queues ordinary chat through the command adapter"),I&&I->GetStringField(TEXT("action"))==TEXT("say")&&I->GetStringField(TEXT("text"))==TEXT("#action buff"));
            if(I&&Fellowship)TestEqual(TEXT("Fellowship prefix selects fellowship chat"),int32(I->GetNumberField(TEXT("channel"))),2048);
        }
    }
    {
        // Original duplicate buttons from AutoCrafter.met.
        Blob->SetStringField(TEXT("blob"),TEXT(R"(<view width="180" height="260" title="Craft"><control type="layout">
<control type="button" name="CustomOne" left="6" top="237" width="75" height="15" text="Apply" setstate="Custom Selection One" actionexpr="setvar[customone, 1]" />
<control type="button" name="CustomOne" left="87" top="237" width="69" height="15" text="To" setstate="Custom Selection Two" actionexpr="setvar[customtwo, 1]" />
</control></view>)"));
        Issues.Reset();
        auto Profile=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,13,NumMeta(0),PropsMeta(Props),TEXT("Default"))}),Issues);
        if(!TestTrue(TEXT("AutoCrafter duplicate buttons import"),Profile.IsValid() && Issues.IsEmpty()))return false;
        Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
        for(int Index=1;Index<=2;++Index)
        {
            auto Snap=MakeShared<FJsonObject>(*S);
            Snap->SetNumberField(TEXT("time"),100);Snap->SetArrayField(TEXT("events"),{});
            FACEPluginVM Buttons;
            if(!Buttons.Load(Script,Error)||!Buttons.Step(Snap,Profile,I,Error)){AddError(Error);return false;}
            const auto& Rows=I->GetArrayField(TEXT("meta_views"))[0]->AsObject()->GetArrayField(TEXT("controls"));
            if(!TestEqual(TEXT("Both original buttons retained"),Rows.Num(),2))return false;
            TestEqual(TEXT("First caption"),Rows[0]->AsObject()->GetStringField(TEXT("text")),FString(TEXT("Apply")));
            TestEqual(TEXT("Second caption"),Rows[1]->AsObject()->GetStringField(TEXT("text")),FString(TEXT("To")));
            auto Edit=JSONMeta(TEXT(R"({"type":"meta_view_edit","view":"chest","control":"CustomOne","operation":"label","value":"First only"})"));
            Snap->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Edit)});Snap->SetNumberField(TEXT("time"),101);
            if(!Buttons.Step(Snap,Profile,I,Error)){AddError(Error);return false;}
            const auto& Edited=I->GetArrayField(TEXT("meta_views"))[0]->AsObject()->GetArrayField(TEXT("controls"));
            TestEqual(TEXT("Name lookup edits first declaration"),Edited[0]->AsObject()->GetStringField(TEXT("text")),FString(TEXT("First only")));
            TestEqual(TEXT("Name lookup leaves other duplicate intact"),Edited[1]->AsObject()->GetStringField(TEXT("text")),FString(TEXT("To")));
            auto Click=JSONMeta(TEXT(R"({"type":"meta_view_click","view":"chest","control":"CustomOne"})"));
            Click->SetNumberField(TEXT("control_index"),Index);
            Snap->SetArrayField(TEXT("events"),{MakeShared<FJsonValueObject>(Click)});Snap->SetNumberField(TEXT("time"),102);
            if(!Buttons.Step(Snap,Profile,I,Error)){AddError(Error);return false;}
            TestEqual(TEXT("Click dispatches its individual original state"),I->GetStringField(TEXT("meta_state")),
                FString(Index==1?TEXT("Custom Selection One"):TEXT("Custom Selection Two")));
        }
    }
    Blob->SetStringField(TEXT("blob"),Xml.Replace(TEXT("type=\"button\""),TEXT("type=\"mystery\"")));
    Issues.Reset();ACEVTProfile::Convert(MetaDocument({RuleMeta(1,13,NumMeta(0),PropsMeta(Props),TEXT("Default"))}),Issues);
    TestFalse(TEXT("Unsupported controls block import"),Issues.IsEmpty());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaLazyExpressions,"ACE.Plugins.VirindiMetaLazyExpressions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaLazyExpressions::RunTest(const FString&)
{
    // Ordinary type 7 actions from t10-south~19.met and t10-south~10.met.
    auto Expr=[](const FString& Source){auto Q=MakeShared<FJsonObject>();Q->SetStringField(TEXT("e"),Source);return PropsMeta(Q);};
    TArray<FString> Issues;
    auto P=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("echo[`[FreeRoam] PULL`,1];echo[`Ready`,15];chatbox[`/vt echo 410_RINGING_NEW_BLOCK`]")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT(R"(ifthen[testvar[ringDir]==0,`setvar[ringDir,\`left\`]`,`0`])")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("getcharattribute_base[1]==50&&getcharattribute_buffed[2.5]==90&&getvar[ringDir]==left&&ifthen[1,`setvar[seq,1];getvar[seq]+2;`]==3&&ifthen[0,`unsupported[]`]==0&&ifthen[0,`unsupported[]`,`3`]==3")),StrMeta(TEXT("Verified")),TEXT("Default"))}),Issues);
    if(!TestTrue(TEXT("Ordinary imported actions compile"),P.IsValid()&&Issues.IsEmpty()))return false;
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    S->SetArrayField(TEXT("attribute_base"),{MakeShared<FJsonValueNumber>(50),MakeShared<FJsonValueNumber>(40)});
    S->SetArrayField(TEXT("attribute_current"),{MakeShared<FJsonValueNumber>(80),MakeShared<FJsonValueNumber>(90)});
    FString Script,Error;J I;FACEPluginVM VM;FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(S,P,I,Error)){AddError(Error);return false;}
    const TArray<TSharedPtr<FJsonValue>>* Messages=nullptr;
    if(!TestTrue(TEXT("Both retail echoes survive the same decision"),I->TryGetArrayField(TEXT("meta_echoes"),Messages) && Messages->Num()==2))return false;
    TestEqual(TEXT("FreeRoam message retained"),(*Messages)[0]->AsObject()->GetStringField(TEXT("text")),FString(TEXT("[FreeRoam] PULL")));
    TestEqual(TEXT("Second echo retains its chat palette"),(*Messages)[1]->AsObject()->GetIntegerField(TEXT("color")),15);
    TestEqual(TEXT("Standalone chatbox reaches the normal echo operation"),I->GetStringField(TEXT("text")),FString(TEXT("410_RINGING_NEW_BLOCK")));
    TestEqual(TEXT("Only chosen branch runs, preserving nested literal and optional false return"),I->GetStringField(TEXT("meta_state")),FString(TEXT("Verified")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTT10NestedLiterals,"ACE.Plugins.VirindiT10NestedLiterals",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTT10NestedLiterals::RunTest(const FString&)
{
    for(const auto& Example:TArray<TPair<FString,FString>>{
        {TEXT(R"VT(`a\nb`)VT"),TEXT("anb")},
        {TEXT(R"VT(`a\\nb`)VT"),TEXT(R"VT(a\nb)VT")},
        {TEXT(R"VT(`a\\\nb`)VT"),TEXT(R"VT(a\nb)VT")},
        {TEXT(R"VT(`a\,\[b\]\!`)VT"),TEXT("a,[b]!")}})
    {
        TArray<FString> Problems;auto Compiled=ACEVTProfile::CompileCommand(TEXT("/ucm mexec ")+Example.Key,Problems);
        if(!TestTrue(TEXT("Quoted retail literal compiles"),Compiled&&Problems.IsEmpty()))return false;
        TestEqual(TEXT("Each compiler layer removes the retail quoting escape"),Compiled->GetObjectField(TEXT("expression"))->GetStringField(TEXT("value")),Example.Value);
    }
    // As supplied in T10Meta/out/before_director/t10_fr~1.met, rules 29 and 31.
    auto Expr=[](const TCHAR* Text){auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("e"),Text);return PropsMeta(E);};
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("$monsters=wobjectfindalllandscapebyobjectclass[5];$packRange=5;$minCount=0;$maxTargetDist=100;$pullRange=100")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT(R"T10($bestDist=9999;listfilter[$monsters,`$currentMob=$1;ifthen[getobjectinternaltype[$currentMob]==7,\`$count=listcount[listfilter[wobjectfindalllandscapebyobjectclass[5],\\`getobjectinternaltype[$1]==7&&coordinatedistancewithz[wobjectgetphysicscoordinates[$currentMob],wobjectgetphysicscoordinates[$1]]<$packRange\\`]];$targetDistance=coordinatedistancewithz[wobjectgetphysicscoordinates[$currentMob],getplayercoordinates[]];ifthen[$count>$minCount&&$targetDistance<$maxTargetDist&&$targetDistance<$bestDist,\\`$targetCount=$count;$target=$currentMob;$bestDist=$targetDistance\\`,\\`nothing\\`]\`,\`invalid\`]`])T10")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("$closeMonsters=listcreate[$target]")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT(R"T10($packBest=9999;clearvar[secondTarget];listfilter[$monsters,`$currentMob=$1;ifthen[getobjectinternaltype[$currentMob]==7&&testvar[target]&&getobjectinternaltype[$target]==7&&isfalse[listcontains[$closeMonsters,$currentMob]],\`$packDist=coordinatedistancewithz[wobjectgetphysicscoordinates[$target],wobjectgetphysicscoordinates[$currentMob]];$count=listcount[listfilter[wobjectfindalllandscapebyobjectclass[5],\\`getobjectinternaltype[$1]==7&&coordinatedistancewithz[wobjectgetphysicscoordinates[$currentMob],wobjectgetphysicscoordinates[$1]]<$packRange\\`]];$distFromPlayer=coordinatedistancewithz[wobjectgetphysicscoordinates[$currentMob],getplayercoordinates[]];ifthen[$packDist>20&&$packDist<=$pullRange&&$count>$minCount&&$distFromPlayer<$maxTargetDist&&$distFromPlayer<$packBest,\\`$secondTargetCount=$count;$secondTarget=$currentMob;$packBest=$distFromPlayer\\`,\\`nothing\\`]\`,\`invalid\`]`])T10")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("wobjectgetid[$target]==40&&wobjectgetid[$secondTarget]==50&&$targetCount==1&&$secondTargetCount==1")),StrMeta(TEXT("TwoPacks")),TEXT("Default"))}),Issues);
    if(!TestTrue(TEXT("Exact T10 rules import"),Profile.IsValid()&&Issues.IsEmpty())){for(const auto& Issue:Issues)AddError(Issue);return false;}
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    FACEPosition Pos;Pos.CellId=0x7f7f0001;Pos.Location.X=80;Pos.Location.Y=80;
    TMap<int32,FACEWorldObject> Monsters;
    for(int32 Id:{40,50})
    {
        FACEWorldObject M;M.Guid=Id;M.ItemType=0x10;M.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;
        M.bHasPosition=true;M.Position=Pos;M.Position.Location.X+=Id==40?10:50;Monsters.Add(Id,M);
    }
    ACEPluginLandscape::FWorld World{&Monsters,1,Pos};
    TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
    auto Snapshot=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":80,"y":80,"z":0},"inventory":[]})"));
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)||!VM.Step(Snapshot,Profile,Intent,Error)){AddError(Error);return false;}
    return TestTrue(TEXT("Nested filter and lazy branches select separate packs"),Intent&&Intent->GetStringField(TEXT("meta_state"))==TEXT("TwoPacks"));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTEndOfDaysDelay,"ACE.Plugins.VirindiDelayedMotion",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTEndOfDaysDelay::RunTest(const FString&)
{
    auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("e"),TEXT("setmotion[Forward,1];delayexec[200,`setmotion[Forward,0]`]"));
    TArray<FString> Issues;auto Profile=ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(E),TEXT("Default"))}),Issues);
    if(!TestTrue(TEXT("EndOfDays timed movement expression imports"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));Profile->SetBoolField(TEXT("buffing"),false);Profile->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":0},"inventory":[],"retail_motion":{"wanted":0,"active":0}})"));
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)){AddError(Error);return false;}
    auto Step=[&](double Time){S->SetNumberField(TEXT("time"),Time);if(VM.Step(S,Profile,Intent,Error))return true;AddError(Error);return false;};
    if(!Step(100.)||!TestTrue(TEXT("Forward motion starts immediately"),Intent&&Intent->HasField(TEXT("retail_motion"))&&Intent->GetIntegerField(TEXT("retail_motion"))==1))return false;
    S->GetObjectField(TEXT("retail_motion"))->SetNumberField(TEXT("wanted"),1);
    if(!Step(100.199)||!TestTrue(TEXT("No release before 200ms"),!Intent||!Intent->HasField(TEXT("retail_motion"))))return false;
    return Step(100.201)&&TestTrue(TEXT("First scheduled decision after 200ms releases motion"),Intent&&Intent->HasField(TEXT("retail_motion"))&&Intent->GetIntegerField(TEXT("retail_motion"))==0);
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTExpressionRemainderTest,"ACE.Plugins.VirindiRemainderModes",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTExpressionRemainderTest::RunTest(const FString&)
{
    auto Case=[&](bool Patched,const TCHAR* Source){
        TArray<FString> Issues;auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("e"),Source);
        auto P=ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(E),StrMeta(TEXT("Passed")),TEXT("Default"))}),Issues);
        if(!P||Issues.Num()){AddError(TEXT("Remainder expression failed to import"));return false;}
        P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
        auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[]})"));
        if(Patched)S->SetBoolField(TEXT("ub_expression_engine"),true);
        FString Script,Error;J I;FACEPluginVM VM;FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
        if(!VM.Load(Script,Error,FString(),FACEPluginVM::CompanionSourceLimit)||!VM.Step(S,P,I,Error)){AddError(Error);return false;}
        return I&&I->GetStringField(TEXT("meta_state"))==TEXT("Passed");
    };
    return TestTrue(TEXT("Default classic VT truncates before remainder"),Case(false,TEXT("(-5.5%2)==-1")))&&
        TestTrue(TEXT("Classic logical operator evaluates both operands"),Case(false,TEXT("(0&&setvar[side,9])==0&&testvar[side]==1")))&&
        TestTrue(TEXT("T10 missing dictionary guard short-circuits in UB mode"),Case(true,TEXT("(testvar[mobs]&&dictsize[$mobs]>0)==0&&(1||setvar[side,9])==1&&testvar[side]==0")))&&
        TestTrue(TEXT("UB logical operations preserve returned values"),Case(true,TEXT("(1&&`right`)==`right`&&(`left`||7)==`left`&&(0||9)==9")))&&
        TestTrue(TEXT("UB compares numeric text according to the left operand"),Case(true,TEXT("(`7`==7)&&(7!=`7`)&&(`ABC`==`abc`)")))&&
        TestTrue(TEXT("Classic keeps text and numbers distinct"),Case(false,TEXT("`7`!=7")))&&
        TestTrue(TEXT("UB keeps fractional operands and dividend sign"),Case(true,TEXT("(-5.5%2)==-1.5&&(3.75%0.5)==0.25")));
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaListExpressions,"ACE.Plugins.VirindiMetaListExpressions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaListExpressions::RunTest(const FString&)
{
    // Retail query text from DerethExploration-ILT.met and t10-south~44.met.
    auto Expr=[](const FString& Source){auto Q=MakeShared<FJsonObject>();Q->SetStringField(TEXT("e"),Source);return PropsMeta(Q);};
    TArray<FString> Issues;
    auto P=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[mapped,listmap[wobjectfindallinventory[],`wobjectgettemplatetype[$1]`]];$MarkerList=listcreate[2,4,8];$MarkerSum=listreduce[$MarkerList,`$2+$1`];$markerText=`I have found `+listreduce[$MarkerList,`$2+$1`]+` Exploration Markers.`")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[closeMonsters,wobjectfindalllandscapebyobjectclass[5]];setvar[1,99]")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[filtered,listfilter[$closeMonsters,`wobjectgetname[$1]#Handler||wobjectgetname[$1]#Slaver`]]")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("$output=listsort[$closeMonsters,`$d1=coordinatedistancewithz[getplayercoordinates[],wobjectgetphysicscoordinates[$1]];$d2=coordinatedistancewithz[getplayercoordinates[],wobjectgetphysicscoordinates[$2]];iif[$d1==$d2,0,iif[$d1<$d2,-1,1]]`];$1=99")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("wobjectgetid[$output{0}]==6&&listsort[listcreate[3,1,2]]{0}==1&&listcount[wobjectfindallinventorybynamerx[`^Stone`]]==2&&listcount[wobjectfindallinventorybynamerx[`^Ring`]]==0&&wobjectgettemplatetype[wobjectfindallinventorybynamerx[`^Stone`]{1}]==600&&listgetitem[listcreate[24836,24831,24838,24844,24840,24842,24829,24847,24846,24830,24850,24851,24849,24837,24835,24854,24833,24848,24828,24839,24841,24843,24832,24834,24845,7040,9324,3673,3674,24853,3670,3672,3671,24852,3680,7338],35]==7338&&wobjectgetid[wobjectfindallinventorybytemplatetype[500.5]{0}]==2&&listcount[wobjectfindallinventorybytemplatetype[600]]==0&&$markerText==`I have found 14 Exploration Markers.`&&$MarkerSum==14&&listcount[$mapped]==2&&listgetitem[$mapped,1]==600&&$mapped{1}==600&&listfromrange[3,5]{0}==3&&-$mapped{1}==-600&&listcount[$filtered]==2&&listcount[listfromrange[3,1]]==0&&$1==99&&testvar[0]==0")),StrMeta(TEXT("Verified")),TEXT("Default"))}),Issues);
    TArray<FString> NestedIssues;
    ACEVTProfile::CompileCommand(TEXT("/ucm mexec listfilter[missingadapter[],1]"),NestedIssues);
    TestTrue(TEXT("Reports the nested failure before validating the outer argument count"),
        NestedIssues.ContainsByPredicate([](const FString& Message){return Message.Contains(TEXT("missingadapter"));}));
    if(!TestTrue(TEXT("Retail list predicates compile"),P.IsValid()&&Issues.IsEmpty()))return false;
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[{"id":2,"wcid":500,"name":"Stone A"},{"id":3,"wcid":600,"name":"Stone B"}],"route_objects":[{"id":4,"object_class":5,"name":"Handler"},{"id":5,"object_class":5,"name":"SlaveR"},{"id":6,"object_class":5,"name":"Other"}],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    TMap<int32,FACEWorldObject> WorldObjects;
    FACEPosition Pos;Pos.CellId=0x7f7f0001;Pos.Location.X=1;
    for(const auto& Value:S->GetArrayField(TEXT("route_objects")))
    {
        const auto Row=Value->AsObject();FACEWorldObject Monster;
        Monster.Guid=int32(Row->GetNumberField(TEXT("id")));Monster.ItemType=0x10;
        Monster.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;
        Monster.bHasPosition=true;Monster.Position=Pos;Monster.Position.Location.X=84+(6-Monster.Guid)*10;Monster.Name=Row->GetStringField(TEXT("name"));
        WorldObjects.Add(Monster.Guid,Monster);
    }
    S->RemoveField(TEXT("route_objects")); // world entries are queried even when the route omitted them
    FACEWorldObject Owned;Owned.Guid=2;Owned.bHasServerPhysicsDescription=true;WorldObjects.Add(2,Owned);
    ACEPluginLandscape::FWorld World{&WorldObjects,1,Pos};
    TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
    FString Script,Error;J I;FACEPluginVM VM;FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(S,P,I,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Inventory map and landscape filter preserve iteration scope"),I->GetStringField(TEXT("meta_state")),FString(TEXT("Verified")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaObjectTest,"ACE.Plugins.VirindiMetaObjectValidity",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaObjectTest::RunTest(const FString&)
{
    auto Expr=[](const FString& Text){auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("e"),Text);return PropsMeta(E);};
    TArray<FString> Issues;
    auto P=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setvar[opened,wobjectgetopencontainer[]]")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("wobjectfindbyid[-2147483647]==0&&wobjectgetid[$opened]==-2147483647&&wobjectisvalid[$opened]==0")),StrMeta(TEXT("Pending")),TEXT("Default")),
        RuleMeta(26,1,Expr(TEXT("wobjectgetid[wobjectfindbyid[-2147483647]]==-2147483647&&wobjectisvalid[$opened]")),StrMeta(TEXT("Valid")),TEXT("Pending")),
        RuleMeta(26,1,Expr(TEXT("wobjectfindbyid[-2147483647]==0&&wobjectgetopencontainer[]==0&&wobjectisvalid[$opened]==0")),StrMeta(TEXT("Gone")),TEXT("Valid"))}),Issues);
    if(!TestTrue(TEXT("Object ID, validity and open-container expressions compile"),P.IsValid()&&Issues.IsEmpty()))return false;
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"container":2147483649,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    TMap<int32,FACEWorldObject> Objects;FACEWorldObject Box;Box.Guid=int32(0x80000001u);Box.bHasServerPhysicsDescription=true;
    Box.bPhysicsDescriptionPending=true;Objects.Add(Box.Guid,Box);FACEPosition Pos;Pos.CellId=0x7f7f0001;
    const ACEPluginLandscape::FWorld World{&Objects,1,Pos};
    TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Open handle retains retail signed ID while awaiting physics"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Pending")));
    Objects[Box.Guid].bPhysicsDescriptionPending=false;S->SetNumberField(TEXT("time"),101);
    if(!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Actual physics confirms a handle on a later tick"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Valid")));
    Objects.Remove(Box.Guid);S->SetNumberField(TEXT("container"),0);S->SetNumberField(TEXT("time"),102);
    if(!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Closing and removing clears open container and validity"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Gone")));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaExpirationTest,"ACE.Plugins.VirindiSpellExpiration",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaExpirationTest::RunTest(const FString&)
{
    auto Expression=[](const TCHAR* Text)
    {
        auto Data=MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("e"),Text);
        return PropsMeta(Data);
    };
    TArray<FString> Issues;
    auto Profile=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(26,1,Expression(TEXT("getspellexpiration[515.8]==12.5&&getspellexpirationbyname[`ACID PROT`]==12.5&&getspellexpiration[700]>1e300&&getcooldownexpiration[3]==3.5&&getcooldownexpiration[15]==-1&&getspellexpiration[777]==0&&getspellexpirationbyname[`unknown`]==-1")),StrMeta(TEXT("Active")),TEXT("Default")),
        RuleMeta(26,1,Expression(TEXT("getspellexpiration[515]==0&&getspellexpirationbyname[`acid prot`]==0")),StrMeta(TEXT("Expired")),TEXT("Active"))}),Issues);
    if(!TestTrue(TEXT("Retail spell timer expressions compile"),Profile.IsValid()&&Issues.IsEmpty()))return false;
    Profile->SetStringField(TEXT("combat"),TEXT("off"));
    Profile->SetBoolField(TEXT("buffing"),false);
    Profile->SetBoolField(TEXT("recovery"),false);
    auto Snapshot=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"inventory":[]})"));
    auto Source=JSONMeta(TEXT(R"({"rows":[{"id":515,"name":"Acid Protection Self I","remaining":12.5},{"id":700,"name":"Permanent","remaining":-1},{"id":4099,"cooldown":true,"remaining":3.5},{"id":4111,"cooldown":true,"remaining":-1}]})"));
    TMap<int32,FACEWorldObject> Objects;
    ACEPluginLandscape::FWorld World{&Objects,1,FACEPosition{}};
    int32 Reads=0;
    World.Enchantments=[&](){++Reads;return Source->GetArrayField(TEXT("rows"));};
    TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
    FString Script,Error;
    J Intent;
    FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(Snapshot,Profile,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Active, absent and permanent timers match retail"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Active")));
    TestEqual(TEXT("One enchantment read serves the whole decision"),Reads,1);
    Source->SetArrayField(TEXT("rows"),{});
    Snapshot->SetNumberField(TEXT("time"),101);
    if(!VM.Step(Snapshot,Profile,Intent,Error)){AddError(Error);return false;}
    TestEqual(TEXT("Removed enchantments disappear on the next tick"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Expired")));
    TestEqual(TEXT("Next tick reads fresh timers once"),Reads,2);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaHeadingTest,"ACE.Plugins.VirindiMetaHeadings",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaHeadingTest::RunTest(const FString&)
{
    // Unmodified FreeRoam-OP1-new.met condition. The portal is absent from route_objects.
    auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),TEXT("abs[getheading[wobjectgetplayer[]]-getheadingto[wobjectfindnearestbyobjectclass[14]]]<45"));
    TArray<FString> Issues;auto P=ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(Props),StrMeta(TEXT("Aligned")),TEXT("Default"))}),Issues);
    if(!TestTrue(TEXT("Retail directional check compiles"),P.IsValid()&&Issues.IsEmpty()))return false;
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    TMap<int32,FACEWorldObject> Objects;FACEPosition Pos;Pos.CellId=0x7f7f0001;Pos.Location=FVector(191,84,12);
    FACEWorldObject Player;Player.Guid=1;Player.bHasPosition=true;Player.bHasServerPhysicsDescription=true;Player.Position=Pos;Objects.Add(1,Player);
    FACEWorldObject Portal=Player;Portal.Guid=2;Portal.ItemType=65536;Portal.Position.CellId=0x807f0001;Portal.Position.Location.X=1;Objects.Add(2,Portal);
    FString Script,Error;J I;FACEPluginVM VM;FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)){AddError(Error);return false;}
    {
        const ACEPluginLandscape::FWorld World{&Objects,1,Pos};TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
        if(!VM.Step(S,P,I,Error)){AddError(Error);return false;}
        TestEqual(TEXT("Facing north while a portal is east leaves the rule idle"),I->GetStringField(TEXT("meta_state")),FString(TEXT("Default")));
    }
    Pos.RotationW=0.70710678f;Pos.RotationXYZ=FVector(0,0,-0.70710678f);S->SetNumberField(TEXT("time"),101);
    {
        const ACEPluginLandscape::FWorld World{&Objects,1,Pos};TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
        if(!VM.Step(S,P,I,Error)){AddError(Error);return false;}
        TestEqual(TEXT("Turning east triggers the real profile's heading rule"),I->GetStringField(TEXT("meta_state")),FString(TEXT("Aligned")));
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTMetaTest,"ACE.Plugins.VirindiRuntime",EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEVTMetaTest::RunTest(const FString&)
{
    FString Script,Error;TArray<FString> Issues;J Intent;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    auto Snap=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"position":{"cell":2139029505,"x":84,"y":84,"z":12},"inventory":[],"action_serial":0,"teleport_sequence":0,"chat_serial":0,"portal_serial":0})"));
    auto Base=[](J P){P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);return P;};
    {
        auto P=Base(ACEVTProfile::Convert(MetaDocument({
            RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("/vt opt set EnableMeta true")),TEXT("Default")),
            RuleMeta(6,1,NumMeta(10),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
        auto S=MakeShared<FJsonObject>(*Snap);FACEPluginVM VM;VM.Load(Script,Error);
        TestTrue(TEXT("Meta enables its own rules"),VM.Step(S,P,Intent,Error));
        P->SetBoolField(TEXT("meta_enabled"),false);P->SetNumberField(TEXT("loot_revision"),1);S->SetNumberField(TEXT("time"),111);
        TestTrue(TEXT("Live UI pause supersedes the old meta option"),VM.Step(S,P,Intent,Error));
        if(Intent){TestEqual(TEXT("Paused meta does not transition"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Default")));TestTrue(TEXT("Diagnostics explain disabled execution"),Intent->GetStringField(TEXT("meta_status")).Contains(TEXT("paused")));}
        P->SetBoolField(TEXT("meta_enabled"),true);P->SetNumberField(TEXT("loot_revision"),2);
        TestTrue(TEXT("UI resume processes the pending timer"),VM.Step(S,P,Intent,Error));
        if(Intent)TestEqual(TEXT("Resumed meta transitions normally"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
    }
    {
        const FString Checks=TEXT("istrue[2]==1&&istrue[0]==0&&istrue[`text`]==0&&isfalse[0]==1&&isfalse[`text`]==0&&isfalse[getcharstringprop[999]]==1")
            TEXT("&&iif[1,3,4]==3&&iif[`text`,3,4]==4&&iif[1,false,true]==false")
            TEXT("&&round[2.5]==2&&round[3.5]==4&&round[-1.5]==-2&&round[-2.5]==-2&&round[2.6]==3")
            TEXT("&&floor[-1.1]==-2&&ceiling[-1.1]==-1&&abs[-3]==3&&strlen[`caf\u00e9`]==4&&strlen[`\U0001f600`]==2")
            TEXT("&&cnumber[`1,250.5`]==1250.5&&cnumber[`bad`]==0&&cnumber[`0x10`]==0&&cnumber[`1e2`]==100&&randint[3,4]==3&&randint[5,5]==5");
        auto Props=MakeShared<FJsonObject>();Props->SetStringField(TEXT("e"),Checks);
        auto Profile=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(Props),StrMeta(TEXT("MathOK")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Scalar utility expressions compile"),Issues.Num(),0);
        FACEPluginVM VM;VM.Load(Script,Error);TestTrue(TEXT("Scalar utility expressions run"),VM.Step(Snap,Profile,Intent,Error));if(!Error.IsEmpty())AddError(Error);
        if(Intent)TestEqual(TEXT("Numeric predicates, midpoint rounding, UTF16 length and exclusive random bounds"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("MathOK")));
        auto Timer=Base(ACEVTProfile::Convert(MetaDocument({
            RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[t,stopwatchstart[stopwatchcreate[]]];setvar[t,stopwatchstop[getvar[t]]]"})"))),TEXT("Default")),
            RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"stopwatchelapsedseconds[getvar[t]]==0"})"))),StrMeta(TEXT("TimerOK")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Nested stopwatch methods compile"),Issues.Num(),0);FACEPluginVM Clock;Clock.Load(Script,Error);TestTrue(TEXT("Stopwatch methods retain object identity"),Clock.Step(Snap,Timer,Intent,Error));
        if(Intent)TestEqual(TEXT("Returned stopwatch can be reused"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("TimerOK")));
        for(const TCHAR* Invalid:{TEXT("floor[`oops`]"),TEXT("randint[5,2]"),TEXT("strlen[3]")})
        {
            auto P=MakeShared<FJsonObject>();P->SetStringField(TEXT("e"),Invalid);auto Bad=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(P),TEXT("Default"))}),Issues));
            FACEPluginVM Guard;Guard.Load(Script,Error);TestFalse(TEXT("Wrong scalar types and reversed bounds stop safely"),Guard.Step(Snap,Bad,Intent,Error));
        }
    }
    {
        auto Properties=JSONMeta(TEXT(R"({"char_ints":{"25":275},"char_quads":{"2":8000000000000},"char_doubles":{"3":0.25},"char_bools":{"10":1,"11":0},"char_strings":{"1":"Player","5":"","9000":"Custom"}})"));
        for(const auto& Field:Properties->Values)Snap->SetField(Field.Key,Field.Value);
        auto TestProps=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"getcharquadprop[2]==8000000000000&&getchardoubleprop[3]==0.25&&getcharboolprop[10]==1&&getcharboolprop[11]==0&&getcharboolprop[999]==0&&strlen[getcharstringprop[5]]==0&&getcharstringprop[9000]==`Custom`&&getcharintprop[25.9]==275"})"))),StrMeta(TEXT("PropertiesOK")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Character property expressions compile"),Issues.Num(),0);FACEPluginVM PropsVM;PropsVM.Load(Script,Error);
        if(!TestTrue(TEXT("Character property types run"),PropsVM.Step(Snap,TestProps,Intent,Error)))AddError(Error);
        if(Intent)TestEqual(TEXT("Server qualities preserve numeric types, empty strings and custom IDs"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("PropertiesOK")));
        for(const TCHAR* Invalid:{TEXT("getcharintprop[`25`]"),TEXT("getcharquadprop[`bad`]"),TEXT("getcharboolprop[2147483648]")})
        {
            auto P=MakeShared<FJsonObject>();P->SetStringField(TEXT("e"),Invalid);auto Bad=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(P),TEXT("Default"))}),Issues));
            FACEPluginVM Guard;Guard.Load(Script,Error);TestFalse(TEXT("Property queries reject nonnumeric or out of range keys"),Guard.Step(Snap,Bad,Intent,Error));
        }
    }
    {
        auto Empty=Base(ACEVTProfile::Convert(MetaDocument({}),Issues));TestEqual(TEXT("Empty retail meta is a valid inactive rule set"),Issues.Num(),0);
        FACEPluginVM Blank;Blank.Load(Script,Error);TestTrue(TEXT("Empty meta executes without actions"),Blank.Step(Snap,Empty,Intent,Error));
        if(Intent)TestFalse(TEXT("Empty meta does not fabricate actions"),Intent->HasField(TEXT("action")));
        auto Missing=JSONMeta(TEXT(R"({"format":"met","tables":[]})"));ACEVTProfile::Convert(Missing,Issues);TestTrue(TEXT("Missing schema still rejected"),Issues.Num()>0);
        auto Noop=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Blank command is an intentional no-op"),Issues.Num(),0);FACEPluginVM NoopVM;NoopVM.Load(Script,Error);TestTrue(TEXT("No-op meta runs"),NoopVM.Step(Snap,Noop,Intent,Error));
    }
    {
        auto ResumeProfile=Base(ACEVTProfile::Convert(MetaDocument({
            RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[count,getvar[count]+1];setvar[clock,stopwatchstart[stopwatchcreate[]]]"})"))),TEXT("Default")),
            RuleMeta(22,1,NumMeta(10),StrMeta(TEXT("Persistent")),TEXT("Default")),
            RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"getvar[count]==1&&stopwatchelapsedseconds[getvar[clock]]>=11"})"))),StrMeta(TEXT("Resumed")),TEXT("Persistent"))}),Issues));
        TestEqual(TEXT("Persistent state timer converts"),Issues.Num(),0);auto O=MakeShared<FJsonObject>(*Snap);O->SetNumberField(TEXT("time"),100);
        FACEPluginVM Paused;Paused.Load(Script,Error);TestTrue(TEXT("Meta starts before pause"),Paused.Step(O,ResumeProfile,Intent,Error));
        O->SetNumberField(TEXT("time"),111);ResumeProfile->SetBoolField(TEXT("ucm_resume"),true);
        TestTrue(TEXT("Persistent timer runs after restart"),Paused.Step(O,ResumeProfile,Intent,Error));
        if(Intent)TestEqual(TEXT("Persistent timer includes stopped time"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Persistent")));
        ResumeProfile->RemoveField(TEXT("ucm_resume"));TestTrue(TEXT("Variables survive restart"),Paused.Step(O,ResumeProfile,Intent,Error));
        if(Intent)TestEqual(TEXT("Restart retains fired rules and stopwatch identity"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Resumed")));
        auto Ordinary=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(6,1,NumMeta(10),StrMeta(TEXT("Elapsed")),TEXT("Default"))}),Issues));
        FACEPluginVM Normal;Normal.Load(Script,Error);O->SetNumberField(TEXT("time"),100);Normal.Step(O,Ordinary,Intent,Error);
        O->SetNumberField(TEXT("time"),111);Ordinary->SetBoolField(TEXT("ucm_resume"),true);Normal.Step(O,Ordinary,Intent,Error);
        if(Intent)TestEqual(TEXT("Ordinary timer resets on restart"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Default")));
        Ordinary->RemoveField(TEXT("ucm_resume"));O->SetNumberField(TEXT("time"),121);Normal.Step(O,Ordinary,Intent,Error);
        if(Intent)TestEqual(TEXT("Ordinary timer expires from resume time"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Elapsed")));
    }
    {
        auto O=MakeShared<FJsonObject>(*Snap);O->SetNumberField(TEXT("selected"),90);
        O->SetArrayField(TEXT("targets"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":90,"name":"Far","distance":40,"object_class":16})"))),MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":91,"name":"Near","distance":10,"object_class":16})")))});
        auto Types=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"getobjectinternaltype[123]==1&&getobjectinternaltype[true]==1&&getobjectinternaltype[`text`]==3&&getobjectinternaltype[listcreate[]]==7&&getobjectinternaltype[stopwatchcreate[]]==7&&getobjectinternaltype[getplayercoordinates[]]==7&&getobjectinternaltype[wobjectgetselection[]]==7&&wobjectgetname[wobjectfindnearestmonster[]]==`Near`&&listcontains[listcreate[wobjectgetplayer[]],wobjectgetplayer[]]"})"))),StrMeta(TEXT("ObjectsOK")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Object type queries compile"),Issues.Num(),0);FACEPluginVM TypesVM;TypesVM.Load(Script,Error);
        TestTrue(TEXT("Typed objects execute"),TypesVM.Step(O,Types,Intent,Error));
        if(Intent)TestEqual(TEXT("Object lookups retain types and reference identity"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("ObjectsOK")));
        for(const TCHAR* Invalid:{TEXT("wobjectgetplayer[]==1"),TEXT("cstr[wobjectgetplayer[]]"),TEXT("`text`&&`other`")})
        {
            auto P=MakeShared<FJsonObject>();P->SetStringField(TEXT("e"),Invalid);auto Bad=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(P),TEXT("Default"))}),Issues));
            FACEPluginVM Guard;Guard.Load(Script,Error);TestFalse(TEXT("Objects are not numeric IDs and strings are not logical operands"),Guard.Step(O,Bad,Intent,Error));
        }
    }
    {
        auto Queries=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"getisspellknown[6150]==1 && getisspellknown[6151]==0"})"))),StrMeta(TEXT("Known")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Spell knowledge query compiles"),Issues.Num(),0);
        auto QuerySnap=MakeShared<FJsonObject>(*Snap);QuerySnap->SetArrayField(TEXT("known_spells"),{NumMeta(6150)});
        FACEPluginVM QueryVM;QueryVM.Load(Script,Error);TestTrue(TEXT("Spell knowledge uses learned IDs even without DAT metadata"),QueryVM.Step(QuerySnap,Queries,Intent,Error));
        if(Intent)TestEqual(TEXT("Spell queries select expected branch"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Known")));
        auto Lookup=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontryuseitem[wobjectfindnearestbynameandobjectclass[37,`^Collector.*$`]]"})"))),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Regex world lookup compiles"),Issues.Num(),0);
        QuerySnap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":10,"name":"Collector East","object_class":37,"distance":9})"))),MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":11,"name":"Collector West","object_class":37,"distance":2})"))),MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":12,"name":"Collector Door","object_class":26,"distance":1})")))});
        FACEPluginVM LookupVM;LookupVM.Load(Script,Error);TestTrue(TEXT("World lookup executes"),LookupVM.Step(QuerySnap,Lookup,Intent,Error));
        if(Intent)TestEqual(TEXT("Nearest matching name and class selected"),Intent->GetNumberField(TEXT("item")),11.);
        ACEVTProfile::CompileCommand(TEXT("/ucm mexec wobjectfindnearestbynameandobjectclass[37,`(?x)name`]"),Issues);TestEqual(TEXT("Extended-mode literal object-name regex imports"),Issues.Num(),0);
        ACEVTProfile::CompileCommand(TEXT("/ucm mexec wobjectfindnearestbynameandobjectclass[37,`(?<open>a)(?<-open>b)`]"),Issues);TestEqual(TEXT("Balancing object-name regex imports"),Issues.Num(),0);
        auto HistoryLookup=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontryuseitem[wobjectfindnearestbynameandobjectclass[37,`^(?<open>a)+(?<-open>b)+(?(open)(?!))$`]]"})"))),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Capture-history world lookup imports"),Issues.Num(),0);
        QuerySnap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":20,"name":"aab","object_class":37,"distance":1})"))),MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":21,"name":"aabb","object_class":37,"distance":3})")))});
        FACEPluginVM HistoryVM;HistoryVM.Load(Script,Error);TestTrue(TEXT("Imported balancing and conditional lookup executes in Lua"),HistoryVM.Step(QuerySnap,HistoryLookup,Intent,Error));
        if(TestTrue(TEXT("Balanced lookup requests an action"),Intent.IsValid()))TestEqual(TEXT("Unbalanced closer object is rejected"),Intent->GetNumberField(TEXT("item")),21.);
        auto DistanceOption=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,11,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"o":"AttackDistance","v":"range"})"))),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Option getter supports bounded map-unit distances"),Issues.Num(),0);
        TestEqual(TEXT("Option getter preserves meters-to-map ratio"),DistanceOption->GetArrayField(TEXT("vt_meta"))[0]->AsObject()->GetObjectField(TEXT("action"))->GetNumberField(TEXT("scale")),240.);
    }
    {
        auto CommandDoc=MetaDocument({RuleMeta(1,8,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"`/vt echo ` + `Argument /vt jump text`"})"))),TEXT("Default"))});
        auto CommandProfile=Base(ACEVTProfile::Convert(CommandDoc,Issues));TestEqual(TEXT("Command expression migration compiles"),Issues.Num(),0);
        auto Expression=CommandProfile->GetArrayField(TEXT("vt_meta"))[0]->AsObject()->GetObjectField(TEXT("action"))->GetObjectField(TEXT("expression"));
        TestEqual(TEXT("Command prefix changes but keeps separator"),Expression->GetObjectField(TEXT("left"))->GetStringField(TEXT("value")),FString(TEXT("/acueucm echo ")));
        TestEqual(TEXT("Command argument is not rewritten"),Expression->GetObjectField(TEXT("right"))->GetStringField(TEXT("value")),FString(TEXT("Argument /vt jump text")));
        FACEPluginVM Commands;Commands.Load(Script,Error);TestTrue(TEXT("Converted dynamic command executes"),Commands.Step(Snap,CommandProfile,Intent,Error));
        if(Intent)TestEqual(TEXT("Dynamic echo has correct payload"),Intent->GetStringField(TEXT("text")),FString(TEXT("Argument /vt jump text")));
    }
    // Real typed meta table -> compiler -> sandbox. Calls preserve ordered actions,
    {
        auto Expressions=Base(ACEVTProfile::Convert(MetaDocument({
            RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[a,listcreate[1,2,1]];setvar[b,listcopy[getvar[a]]];listinsert[getvar[a],4,1];listremove[getvar[a],1];listremoveat[getvar[a],1]"})"))),TEXT("Default")),
            RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"listcount[getvar[a]]==2 && listgetitem[getvar[a],0]==4 && listgetitem[getvar[a],1]==1 && listcount[getvar[b]]==3 && listindexof[getvar[b],1]==0 && listlastindexof[getvar[b],1]==2 && listcontains[getvar[b],2]==1 && listgetitem[listreverse[getvar[b]],1]==2"})"))),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("List expressions compile"),Issues.Num(),0);FACEPluginVM Lists;Lists.Load(Script,Error);
        TestTrue(TEXT("List operations execute"),Lists.Step(Snap,Expressions,Intent,Error));
        if(Intent)TestEqual(TEXT("List mutation, zero-based indexes and copy independence"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
        auto Cycle=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[a,listcreate[]];setvar[b,listcreate[getvar[a]]];listadd[getvar[a],getvar[b]]"})"))),TEXT("Default"))}),Issues));
        FACEPluginVM Cyclic;Cyclic.Load(Script,Error);TestFalse(TEXT("Indirect list cycle is rejected"),Cyclic.Step(Snap,Cycle,Intent,Error));
        auto CountSnap=MakeShared<FJsonObject>(*Snap);
        CountSnap->SetArrayField(TEXT("inventory"),{
            MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":101,"wcid":42,"name":"Red Scarab","max_stack":100,"count":7})"))),
            MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":102,"wcid":42,"name":"Red Scarab","max_stack":1,"count":9})"))),
            MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":103,"wcid":43,"name":"Blue Scarab","max_stack":100,"count":0})")))});
        auto Counts=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"getinventorycountbytemplatetype[42]==8 && getitemcountininventorybyname[`red scarab`]==8 && getitemcountininventorybynamerx[`scarab$`]==9"})"))),StrMeta(TEXT("Counted")),TEXT("Default"))}),Issues));
        FACEPluginVM CountsVM;
        if(!CountsVM.Load(Script,Error)||!CountsVM.Step(CountSnap,Counts,Intent,Error)||!Intent){AddError(Error);return false;}
        TestEqual(TEXT("Retail inventory expressions count stacks and individual items"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Counted")));
        auto FellowshipSnap=MakeShared<FJsonObject>(*Snap);FellowshipSnap->SetStringField(TEXT("world_name"),TEXT("TestWorld"));
        FellowshipSnap->SetNumberField(TEXT("burden_percent"),98.75);
        FellowshipSnap->SetObjectField(TEXT("position"),JSONMeta(TEXT(R"({"cell":4294901767})")));
        FellowshipSnap->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":2,"slots":16777216,"equipped":true})")))});
        FellowshipSnap->SetNumberField(TEXT("combat_mode"),8);FellowshipSnap->SetNumberField(TEXT("vitae_penalty"),15);FellowshipSnap->SetNumberField(TEXT("meta_unix_time"),1720000000.5);
        FellowshipSnap->SetObjectField(TEXT("fellowship"),JSONMeta(TEXT(R"({"valid":true,"name":"Test","leader":1,"open":false,"members":[{"id":2,"name":"Zed"},{"id":1,"name":"Alice"}]})")));
        FellowshipSnap->SetStringField(TEXT("character_name"),TEXT("Zed"));
        FellowshipSnap->SetArrayField(TEXT("character_names"),{MakeShared<FJsonValueString>(TEXT("Reawakener")),MakeShared<FJsonValueString>(TEXT("Zed"))});
        auto Fellow=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"vitae[]>=10 && (100-vitae[])/100==0.85 && getcharburden[]<=99 && getequippedweapontype[]==Wand && getplayerlandblock[]==4294901760 && getcombatstate[]==Magic && getunixtime[]>1720000000 && hexstr[-1.9]==`0xFFFFFFFF` && sqrt[9]==3 && sin[0]==0 && cos[0]==1 && tan[0]==0 && acos[1]==0 && asin[0]==0 && atan[0]==0 && getworldname[]==TestWorld && getcharacterindex[`AWAK`]==0 && getcharacterindex[``]==1 && getcharacterindex[`absent`]==-1 && getfellowshipisleader[]==1 && getfellowshipcanrecruit[]==1 && getfellowshipcount[]==2 && listgetitem[getfellownames[],0]==Alice && listgetitem[getfellowids[],0]==1"})"))),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Fellowship queries compile"),Issues.Num(),0);FACEPluginVM FellowVM;FellowVM.Load(Script,Error);
        TestTrue(TEXT("Fellowship snapshot queries run"),FellowVM.Step(FellowshipSnap,Fellow,Intent,Error));
        if(Intent)TestEqual(TEXT("World and fellowship values select branch"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
        auto Give=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontrygiveitem[wobjectfindininventorybynamerx[`^Aerlinthe.*Note$`],wobjectfindnearestbyobjectclass[37]]"})"))),TEXT("Default"))}),Issues));
        auto GiveSnap=MakeShared<FJsonObject>(*Snap);GiveSnap->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":10,"name":"Aerlinthe C Note","equipped":false})")))});
        GiveSnap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":20,"name":"Collector","object_class":37,"distance":2})")))});
        // wobjectfindnearestbyobjectclass reads the client's world objects (metalandscape nearest_class), not route_objects,
        // so the NPC also has to exist there: object class 37 is a creature that isn't attackable.
        TMap<int32,FACEWorldObject> GiveWorld;FACEPosition GiveHere;GiveHere.CellId=0x7f7f0001;
        {FACEWorldObject Npc;Npc.Guid=20;Npc.Name=TEXT("Collector");Npc.ItemType=16;Npc.bHasPosition=true;Npc.bHasServerPhysicsDescription=true;
         Npc.Position=GiveHere;Npc.Position.Location.X+=2;GiveWorld.Add(20,Npc);}
        const ACEPluginLandscape::FWorld GiveReader{&GiveWorld,1,GiveHere};
        TGuardValue<const ACEPluginLandscape::FWorld*> GiveGuard(ACEPluginLandscape::Reader,&GiveReader);
        FACEPluginVM GiveVM;GiveVM.Load(Script,Error);if(!TestTrue(TEXT("Give expression executes"),GiveVM.Step(GiveSnap,Give,Intent,Error)))AddError(Error);
        if(Intent){TestEqual(TEXT("Give emits normal give intent"),Intent->GetStringField(TEXT("action")),FString(TEXT("give")));TestEqual(TEXT("Give targets resolved NPC"),Intent->GetNumberField(TEXT("target")),20.);}
    }
    {
        auto CastProfile=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontrycastbyid[157]"})"))),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Cast-by-id adapter compiles"),Issues.Num(),0);
        auto S=MakeShared<FJsonObject>(*Snap);S->SetNumberField(TEXT("combat_mode"),8);
        auto Wand=JSONMeta(TEXT(R"({"id":8,"type":32768,"name":"Orb","equipped":true,"can_wield":true,"identified":true})"));
        auto Spell=JSONMeta(TEXT(R"({"id":157,"power":50,"skill":200,"known":true,"caster_target":true,"scarabs":{"Lead Scarab":1}})"));
        S->SetArrayField(TEXT("spells"),{MakeShared<FJsonValueObject>(Spell)});
        S->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Wand)});
        FACEPluginVM Missing;Missing.Load(Script,Error);TestTrue(TEXT("Cast without scarab evaluates safely"),Missing.Step(S,CastProfile,Intent,Error));if(Intent)TestFalse(TEXT("Missing scarab prevents cast"),Intent->HasField(TEXT("action")));
        S->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(Wand),MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":9,"name":"Lead Scarab","count":1})")))});
        FACEPluginVM CastVM;CastVM.Load(Script,Error);TestTrue(TEXT("Eligible expression cast executes"),CastVM.Step(S,CastProfile,Intent,Error));
        if(Intent){TestEqual(TEXT("Cast emits normal spell request"),Intent->GetStringField(TEXT("action")),FString(TEXT("cast")));TestEqual(TEXT("Self expression targets player"),Intent->GetNumberField(TEXT("target")),1.);}
        S->SetNumberField(TEXT("time"),101);CastVM.Step(S,CastProfile,Intent,Error);if(Intent)TestFalse(TEXT("Expression cast waits for server completion"),Intent->HasField(TEXT("action")));
        auto EquipProfile=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontryequipanywand[]"})"))),TEXT("Default"))}),Issues));
        Wand->SetBoolField(TEXT("equipped"),false);FACEPluginVM EquipVM;EquipVM.Load(Script,Error);EquipVM.Step(S,EquipProfile,Intent,Error);
        if(Intent)TestEqual(TEXT("Equip expression takes equipment step"),Intent->GetStringField(TEXT("action")),FString(TEXT("equip")));
        auto Inventory=S->GetArrayField(TEXT("inventory"));
        Inventory.Add(MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":20,"wcid":20,"name":"Essence","type":128,"identified":true,"pet_device":true})"))));
        S->SetArrayField(TEXT("inventory"),Inventory);
        for(uint32 Selected:{20u,999u})
        {
            EquipProfile->SetArrayField(TEXT("weapon_items"),{MakeShared<FJsonValueNumber>(Selected)});
            FACEPluginVM PetPool;TestTrue(TEXT("Meta pet-pool policy loads"),PetPool.Load(Script,Error));
            TestTrue(TEXT("Meta equipment expression executes"),PetPool.Step(S,EquipProfile,Intent,Error));
            if(!TestTrue(TEXT("Meta returns an intent"),Intent.IsValid()))continue;
            if(Selected==20)
            {
                TestEqual(TEXT("Essence-only selection permits a meta to equip a wand"),Intent->GetStringField(TEXT("action")),FString(TEXT("equip")));
                TestEqual(TEXT("Meta equips the wand, not the essence"),Intent->GetNumberField(TEXT("item")),8.);
            }
            else TestFalse(TEXT("Missing weapon selection stays restrictive for metas"),Intent->HasField(TEXT("action")));
        }
    }
    // Real typed meta table -> compiler -> sandbox. Calls preserve ordered actions,
    // timers fire once per state entry, expressions use the VT bracket syntax.
    auto Doc=MetaDocument({
        RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[count, 2+3*4]"})"))),TEXT("Default")),
        RuleMeta(26,5,PropsMeta(JSONMeta(TEXT(R"({"e":"getvar[count]==14"})"))),PropsMeta(JSONMeta(TEXT(R"({"st":"Worker","ret":"Done"})"))),TEXT("Default")),
        RuleMeta(6,6,NumMeta(2),NumMeta(0),TEXT("Worker")),
        RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("/vt opt set EnableNav true")),TEXT("Done"))});
    auto P=Base(ACEVTProfile::Convert(Doc,Issues));TestEqual(TEXT("Executable meta compiles"),Issues.Num(),0);FACEPluginVM VM;TestTrue(TEXT("Runtime loads"),VM.Load(Script,Error));
    TestTrue(TEXT("Meta executes"),VM.Step(Snap,P,Intent,Error));if(!Intent){AddError(Error);return false;}
    TestEqual(TEXT("Expression and call enter Worker"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Worker")));
    Snap->SetNumberField(TEXT("time"),101);VM.Step(Snap,P,Intent,Error);TestEqual(TEXT("Timer waits"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Worker")));
    Snap->SetNumberField(TEXT("time"),102);VM.Step(Snap,P,Intent,Error);TestEqual(TEXT("Return resumes supplied state"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
    VM.Step(Snap,P,Intent,Error);TestEqual(TEXT("Empty route from a meta shows its state instead of recording advice"),Intent->GetStringField(TEXT("status")),FString(TEXT("Meta Done: waiting for a route or trigger")));
    TestFalse(TEXT("Transient option does not mutate saved profile"),P->HasField(TEXT("navigation")));
    // Unsupported operations must invalidate the whole import, even in unused states.
    ACEVTProfile::Convert(MetaDocument({RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("/mf login OtherCharacter")),TEXT("Unused"))}),Issues);
    TestTrue(TEXT("External login plugin rejected"),Issues.Num()>0);
    ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"setvar[x,broken[]]"})"))),TEXT("Default"))}),Issues);
    TestTrue(TEXT("Unknown expression function rejected"),Issues.Num()>0);
    // Incoming chat is still evaluated while the game action gate is busy.
    auto Chat=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(4,1,StrMeta(TEXT("^Quest complete$")),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
    FACEPluginVM ChatVM;ChatVM.Load(Script,Error);ChatVM.Step(Snap,Chat,Intent,Error);Snap->SetBoolField(TEXT("busy"),true);
    Snap->SetArrayField(TEXT("chat_events"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"serial":1,"text":"Quest complete"})")))});
    ChatVM.Step(Snap,Chat,Intent,Error);TestEqual(TEXT("Chat transitions while action pending"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));Snap->SetBoolField(TEXT("busy"),false);
    // Pause and recall waypoints are actions at the current position, not walks
    // to the old recording location. A final portal/recall completes on arrival.
    auto Nav=ACEVTProfile::Read(TEXT("uTank2 NAV 1.2\n4\n2\n3\n1\n1\n0\n0\n1500\n1\n0\n0\n0.05\n0\n1234\n"),TEXT("nav"),Error);
    auto Route=Base(ACEVTProfile::Convert(Nav,Issues));Route->SetBoolField(TEXT("navigation"),true);FACEPluginVM RouteVM;RouteVM.Load(Script,Error);
    RouteVM.Step(Snap,Route,Intent,Error);TestEqual(TEXT("Pause does not walk to recording location"),Intent->GetStringField(TEXT("status")),FString(TEXT("Pausing on route")));
    Snap->SetNumberField(TEXT("time"),104);RouteVM.Step(Snap,Route,Intent,Error);
    Snap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":1234,"name":"Portal","distance":0})")))});
    RouteVM.Step(Snap,Route,Intent,Error);TestEqual(TEXT("Terminal portal can be used"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
    Snap->SetNumberField(TEXT("teleport_sequence"),1);Snap->SetBoolField(TEXT("portal_space"),true);RouteVM.Step(Snap,Route,Intent,Error);TestEqual(TEXT("Portal waits for world ready"),Intent->GetNumberField(TEXT("route_point")),2.);
    Snap->SetBoolField(TEXT("portal_space"),false);RouteVM.Step(Snap,Route,Intent,Error);RouteVM.Step(Snap,Route,Intent,Error);TestEqual(TEXT("Once route stops at end"),Intent->GetStringField(TEXT("status")),FString(TEXT("Route complete")));
    // Circular wraps; linear retraces without repeating the end point.
    for(int Mode=1;Mode<=2;++Mode)
    {
        auto RP=Base(JSONMeta(TEXT(R"({"navigation":true,"route":[{"cell":2139029505,"x":84,"y":84,"z":12},{"cell":2139029505,"x":86,"y":84,"z":12},{"cell":2139029505,"x":88,"y":84,"z":12}]})")));
        RP->SetBoolField(TEXT("loop_route"),Mode==1);RP->SetBoolField(TEXT("reverse_route"),Mode==2);FACEPluginVM M;M.Load(Script,Error);
        for(int X=84;X<=88;X+=2){Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("x"),X);M.Step(Snap,RP,Intent,Error);}
        M.Step(Snap,RP,Intent,Error);TestEqual(TEXT("Route end target"),Intent->GetNumberField(TEXT("x")),Mode==1?84.:86.);
    }
    auto Jump=ACEVTProfile::Read(TEXT("uTank2 NAV 1.2\n4\n1\n9\n0\n0\n0\n0\n90\nTrue\n750.00004\n"),TEXT("nav"),Error);
    auto JP=ACEVTProfile::Convert(Jump,Issues);TestEqual(TEXT("Jump supported"),Issues.Num(),0);auto Pt=JP->GetArrayField(TEXT("route"))[0]->AsObject();TestEqual(TEXT("Jump strafe suffix"),Pt->GetNumberField(TEXT("strafe")),-1.);TestEqual(TEXT("Jump charge"),Pt->GetNumberField(TEXT("charge")),.75);TestEqual(TEXT("Heading to Unreal yaw"),Pt->GetNumberField(TEXT("heading")),180.);
    auto Blob=MakeShared<FJsonObject>();Blob->SetStringField(TEXT("blob"),TEXT("Test.nav\n1\nuTank2 NAV 1.2\n4\n1\n0\n0\n0\n0.05\n0\n"));
    auto Embedded=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,4,NumMeta(0),MakeShared<FJsonValueObject>(Blob),TEXT("Default")),RuleMeta(7,1,NumMeta(0),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
    FACEPluginVM EVM;EVM.Load(Script,Error);TestTrue(TEXT("Embedded route executes"),EVM.Step(Snap,Embedded,Intent,Error));
    TestEqual(TEXT("Nav-empty observes newly loaded route"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Default")));
    const A* Overlay=nullptr;TestTrue(TEXT("Embedded route reaches native overlay output"),Intent->TryGetArrayField(TEXT("runtime_route"),Overlay)&&Overlay->Num()==1);
    auto Monsters=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(16,1,PropsMeta(JSONMeta(TEXT(R"({"r":5})"))),StrMeta(TEXT("Clear")),TEXT("Default"))}),Issues));
    Snap->SetArrayField(TEXT("targets"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":5,"name":"Rat","distance":6})")))});
    FACEPluginVM MVM;MVM.Load(Script,Error);MVM.Step(Snap,Monsters,Intent,Error);TestEqual(TEXT("Monster ranges are meters, not map units"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Clear")));
    Snap->SetArrayField(TEXT("targets"),{});
    auto Uses=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("/mt use Key on Door")),TEXT("Default")),RuleMeta(1,2,NumMeta(0),StrMeta(TEXT("/mt use Door")),TEXT("Default"))}),Issues));
    TestEqual(TEXT("Named use and apply compile"),Issues.Num(),0);
    Snap->SetArrayField(TEXT("inventory"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":9,"name":"Key","count":1})")))});
    Snap->SetArrayField(TEXT("route_objects"),{MakeShared<FJsonValueObject>(JSONMeta(TEXT(R"({"id":10,"name":"Door","distance":1})")))});
    FACEPluginVM UVM;UVM.Load(Script,Error);UVM.Step(Snap,Uses,Intent,Error);TestEqual(TEXT("Key applies to chosen door"),Intent->GetStringField(TEXT("action")),FString(TEXT("apply_item")));TestEqual(TEXT("Correct target"),Intent->GetNumberField(TEXT("target")),10.);
    UVM.Step(Snap,Uses,Intent,Error);TestFalse(TEXT("Next use waits for server response"),Intent->HasField(TEXT("action")));
    auto Receipt=JSONMeta(TEXT(R"({"type":"use","source":9,"target":10,"action_serial":1,"error":0})"));
    Receipt->SetNumberField(TEXT("requested_at"),Snap->GetNumberField(TEXT("time")));Snap->SetArrayField(TEXT("action_events"),{MakeShared<FJsonValueObject>(Receipt)});
    Snap->SetNumberField(TEXT("action_serial"),1);UVM.Step(Snap,Uses,Intent,Error);TestEqual(TEXT("Next use follows completion"),Intent->GetStringField(TEXT("action")),FString(TEXT("use_world")));
    Receipt->SetNumberField(TEXT("source"),10);Receipt->SetNumberField(TEXT("action_serial"),2);Receipt->SetNumberField(TEXT("error"),1);
    Snap->SetNumberField(TEXT("action_serial"),2);Snap->SetNumberField(TEXT("action_error"),1);UVM.Step(Snap,Uses,Intent,Error);TestEqual(TEXT("Failed interaction pauses meta"),Intent->GetStringField(TEXT("action")),FString(TEXT("activity_failed")));
    auto Edge=ACEVTProfile::Read(TEXT("uTank2 NAV 1.2\n4\n1\n0\n-101.950012143709\n18.0138335307439\n-0.474979146321615\n0\n"),TEXT("nav"),Error);
    auto EP=ACEVTProfile::Convert(Edge,Issues);TestEqual(TEXT("Dungeon point just beyond block zero imports"),Issues.Num(),0);TestTrue(TEXT("Negative local position is preserved"),EP->GetArrayField(TEXT("route"))[0]->AsObject()->GetNumberField(TEXT("x"))<0);
    {
        auto QuerySnap=MakeShared<FJsonObject>(*Snap);QuerySnap->SetObjectField(TEXT("skills"),JSONMeta(TEXT(R"({"21":{"base":100,"current":150,"training":3}})")));
        QuerySnap->SetObjectField(TEXT("char_ints"),JSONMeta(TEXT(R"({"25":275})")));QuerySnap->SetNumberField(TEXT("base_health"),80);
        auto Queries=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"touchvar[test]==0 && testvar[test] && touchvar[test]==1 && getcharintprop[25]==275 && getcharintprop[999]==0 && getcharskill_base[21]==100 && getcharskill_buffed[21]==150 && getcharskill_traininglevel[21]==3 && getcharvital_current[1]==100 && getcharvital_base[1]==80 && getcharvital_buffedmax[1]==100 && getobjectinternaltype[wobjectgetplayer[]]==7 && wobjectgetobjectclass[wobjectgetplayer[]]==24 && getplayerlandcell[]==2139029505"})"))),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Character expression adapters compile"),Issues.Num(),0);FACEPluginVM CharacterVM;CharacterVM.Load(Script,Error);TestTrue(TEXT("Character queries run"),CharacterVM.Step(QuerySnap,Queries,Intent,Error));if(Intent)TestEqual(TEXT("Character queries match snapshot"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
        auto Coordinates=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(26,1,PropsMeta(JSONMeta(TEXT(R"({"e":"coordinategetns[coordinateparse[`12.5S, 34.25E`]]==-12.5 && coordinategetwe[coordinateparse[`12.5S, 34.25E`]]==34.25 && coordinategetz[getplayercoordinates[]]==0.05 && coordinatedistanceflat[coordinateparse[`0N, 0E`],coordinateparse[`0N, 1E`]]==240 && coordinatedistancewithz[coordinateparse[`0N, 0E`],coordinateparse[`0N, 1E`]]==240 && coordinateparse[invalid]==0"})"))),StrMeta(TEXT("Done")),TEXT("Default"))}),Issues));
        TestEqual(TEXT("Coordinate expressions compile"),Issues.Num(),0);FACEPluginVM Geo;Geo.Load(Script,Error);TestTrue(TEXT("Coordinate queries run"),Geo.Step(QuerySnap,Coordinates,Intent,Error));if(Intent)TestEqual(TEXT("Distance expressions use meters and coordinate axes use map units"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Done")));
        auto Select=Base(ACEVTProfile::Convert(MetaDocument({RuleMeta(1,7,NumMeta(0),PropsMeta(JSONMeta(TEXT(R"({"e":"actiontryselect[wobjectgetplayer[]]"})"))),TEXT("Default"))}),Issues));
        FACEPluginVM Self;Self.Load(Script,Error);TestTrue(TEXT("Self selection runs"),Self.Step(QuerySnap,Select,Intent,Error));if(Intent){TestEqual(TEXT("Self selection reaches host intent"),Intent->GetStringField(TEXT("action")),FString(TEXT("select")));TestEqual(TEXT("Self GUID retained"),Intent->GetNumberField(TEXT("target")),1.);}
    }
    {
        TArray<FString> CommandIssues;
        auto Tap=ACEVTProfile::CompileCommand(TEXT("/vt tapjump"),CommandIssues);TestEqual(TEXT("Tap jump has 100ms charge"),Tap->GetNumberField(TEXT("charge")),.1);
        auto Mark=ACEVTProfile::CompileCommand(TEXT("/vt setattackbar 0.75"),CommandIssues);TestEqual(TEXT("Attack mark command converts"),CommandIssues.Num(),0);
        FACEPluginVM MarkVM;MarkVM.Load(Script,Error);auto CommandProfile=Base(MakeShared<FJsonObject>());CommandProfile->SetArrayField(TEXT("ucm_commands"),{MakeShared<FJsonValueObject>(Mark)});TestTrue(*Error,MarkVM.Step(Snap,CommandProfile,Intent,Error));
        TestEqual(TEXT("Attack mark dispatches to native UI"),Intent->GetStringField(TEXT("action")),FString(TEXT("attack_bar")));TestEqual(TEXT("Attack mark preserves fraction"),Intent->GetNumberField(TEXT("power")),.75);
        ACEVTProfile::CompileCommand(TEXT("/vt setattackbar 1.1"),CommandIssues);TestTrue(TEXT("Out-of-range mark rejected"),CommandIssues.Num()>0);
        CommandIssues.Reset();auto Reverse=ACEVTProfile::CompileCommand(TEXT("/vt reverseroute"),CommandIssues);
        Snap->GetObjectField(TEXT("position"))->SetNumberField(TEXT("x"),84);
        FACEPluginVM ReverseVM;ReverseVM.Load(Script,Error);CommandProfile=Base(JSONMeta(TEXT(R"({"navigation":true,"loop_route":true,"route":[{"cell":2139029505,"x":84,"y":84,"z":12},{"cell":2139029505,"x":85,"y":84,"z":12},{"cell":2139029505,"x":90,"y":84,"z":12}]})")));
        CommandProfile->SetArrayField(TEXT("ucm_commands"),{MakeShared<FJsonValueObject>(Reverse)});ReverseVM.Step(Snap,CommandProfile,Intent,Error);CommandProfile->RemoveField(TEXT("ucm_commands"));ReverseVM.Step(Snap,CommandProfile,Intent,Error);
        TestTrue(*Error,ReverseVM.Step(Snap,CommandProfile,Intent,Error));
        TestEqual(TEXT("Reversed circular route wraps from first to final point"),Intent->GetNumberField(TEXT("x")),90.);
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEVTUBFunctionsTest,"ACE.Plugins.UBMetaFunctions",EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEVTUBFunctionsTest::RunTest(const FString&)
{
    // UtilityBelt expression functions used by real metas (fellow, salvage and aug metas).
    auto Expr=[](const FString& Text){auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("e"),Text);return PropsMeta(E);};
    TArray<FString> Issues;
    auto P=ACEVTProfile::Convert(MetaDocument({
        RuleMeta(26,1,Expr(TEXT("listpop[listcreate[1,2,3]]==3&&listpop[listcreate[1,2,3],0]==1&&tostring[2]==`2`&&tostring[true]==`True`&&tostring[listcreate[1,2]]==`[1,2]`&&vtmacroenabled[]")
            TEXT("&&getfreeitemslots[]==40&&getfreecontainerslots[]==3&&getfreeitemslots[wobjectfindininventorybyname[Pack]]==12&&getfreecontainerslots[wobjectfindininventorybyname[Pack]]==0")
            TEXT("&&listcount[wobjectfindallinventorybyobjectclass[16]]==1&&listcount[wobjectfindallbytemplatetype[2434]]==2&&listcount[wobjectfindallbynamerx[`^Mana`]]==2&&ustopen[]==1")),StrMeta(TEXT("Read")),TEXT("Default")),
        RuleMeta(1,7,NumMeta(0),Expr(TEXT("setcombatstate[Magic];uboptset[`VTank.FixPortalLoops`,true];clearallpvars[];ustadd[wobjectfindininventorybyname[`Iron Sword`]];ustsalvage[];chatbox[`/ub fellow create Test`];chatbox[`/ub mexec setvar[ubm,7]`];chatbox[`/ub Logoff`];chatbox[`/ub quit`];vtsetmetastate[Done]")),TEXT("Read")),
        RuleMeta(26,1,Expr(TEXT("getvar[ubm]==7")),StrMeta(TEXT("Mexec")),TEXT("Done"))}),Issues);
    if(!TestTrue(TEXT("UB functions compile"),P.IsValid()&&Issues.IsEmpty())){for(const auto& I:Issues)AddError(I);return false;}
    P->SetStringField(TEXT("combat"),TEXT("off"));P->SetBoolField(TEXT("buffing"),false);P->SetBoolField(TEXT("recovery"),false);
    auto S=JSONMeta(TEXT(R"({"time":100,"player":1,"health":100,"max_health":100,"mana":100,"max_mana":100,"nearest":0,"combat_mode":1,"position":{"cell":2139029505,"x":84,"y":84,"z":12},)")
        TEXT(R"("main_pack_slots":40,"free_container_slots":3,"pack_free_slots":{"300":12},"ucm_pvars":{"a":1,"b":"x"},"inventory":[{"id":300,"wcid":166,"name":"Pack","object_class":21},)")
        TEXT(R"({"id":301,"wcid":2434,"name":"Mana Stone","object_class":16},{"id":302,"wcid":5000,"name":"Ust","object_class":40},{"id":303,"wcid":7000,"name":"Iron Sword","object_class":1,"identified":true,"workmanship":5,"material":61}]})"));
    TMap<int32,FACEWorldObject> Objects;FACEPosition Pos;Pos.CellId=0x7f7f0001;Pos.Location.X=1;
    FACEWorldObject Shard;Shard.Guid=500;Shard.WeenieClassId=2434;Shard.Name=TEXT("Mana Shard");Shard.bHasPosition=true;Shard.Position=Pos;Shard.bHasServerPhysicsDescription=true;
    Objects.Add(Shard.Guid,Shard);
    const ACEPluginLandscape::FWorld World{&Objects,1,Pos};
    TGuardValue<const ACEPluginLandscape::FWorld*> Reader(ACEPluginLandscape::Reader,&World);
    FString Script,Error;J Intent;FACEPluginVM VM;
    FFileHelper::LoadFileToString(Script,*(IPluginManager::Get().FindPlugin(TEXT("ACEClient"))->GetBaseDir()/TEXT("ClientMods/ucm/main.lua")));
    if(!VM.Load(Script,Error)||!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
    if(!TestEqual(TEXT("Read-only UB functions match retail"),Intent->GetStringField(TEXT("meta_state")),FString(TEXT("Read"))))return false;
    bool Combat=false,Option=false,Cleared=false,Salvage=false,UBCommand=false,Mexec=false,Logout=false,Quit=false;
    for(int32 i=1;i<12;++i)
    {
        S->SetNumberField(TEXT("time"),100+i);
        if(!VM.Step(S,P,Intent,Error)){AddError(Error);return false;}
        if(!Intent)continue;
        FString Action;Intent->TryGetStringField(TEXT("action"),Action);
        if(Action==TEXT("combat_mode")&&Intent->GetNumberField(TEXT("mode"))==8)Combat=true;
        if(Action==TEXT("plugin_command")&&Intent->GetStringField(TEXT("text"))==TEXT("utilitybelt opt set VTank.FixPortalLoops true"))Option=true;
        if(Action==TEXT("salvage")&&Intent->GetNumberField(TEXT("item"))==303)Salvage=true;
        if(Action==TEXT("plugin_command")&&Intent->GetStringField(TEXT("text"))==TEXT("utilitybelt fellow create Test"))UBCommand=true;
        if(Action==TEXT("logout"))Logout=true;
        if(Action==TEXT("client_quit"))Quit=true;
        FString State;if(Intent->TryGetStringField(TEXT("meta_state"),State)&&State==TEXT("Mexec"))Mexec=true;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if(Intent->TryGetArrayField(TEXT("ucm_pvar_rows"),Rows)&&Rows->Num()==2)
        {
            Cleared=true;
            for(const auto& Row:*Rows)Cleared&=Row->AsObject()->GetBoolField(TEXT("remove"));
            S->SetObjectField(TEXT("ucm_pvars"),MakeShared<FJsonObject>());
        }
    }
    TestTrue(TEXT("setcombatstate queues magic mode"),Combat);
    TestTrue(TEXT("uboptset sends /ub opt set to the UtilityBelt companion"),Option);
    TestTrue(TEXT("clearallpvars removes every character variable"),Cleared);
    TestTrue(TEXT("ustsalvage queues the panel item for salvage"),Salvage);
    TestTrue(TEXT("/ub commands in metas go to the UtilityBelt companion"),UBCommand);
    TestTrue(TEXT("/ub mexec evaluates the expression in UCM"),Mexec);
    TestTrue(TEXT("/ub logoff logs out through UCM"),Logout);
    TestTrue(TEXT("/ub quit closes the client through UCM"),Quit);
    return true;
}
#endif
