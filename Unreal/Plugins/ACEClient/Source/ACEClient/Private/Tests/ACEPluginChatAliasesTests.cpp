#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Mods/ACEPluginVM.h"
#include "Mods/ACEPluginChatAliases.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPluginChatAliasesTest,"ACE.Plugins.ChatAliases",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEPluginChatAliasesTest::RunTest(const FString&)
{
    FACEClientPlugin Plugin;
    Plugin.Companion=true;
    Plugin.Permissions={TEXT("chat_filter"),TEXT("commands")};
    FACEPluginVM VM;
    FString Error;
    auto Empty=MakeShared<FJsonObject>();
    TSharedPtr<FJsonObject> Out;
    if(!TestTrue(TEXT("Alias companion loads"),VM.Load(TEXT("return function() return {chat_aliases={{id='first',pattern='^hi (?<name>[a-z]+)(?: (?<title>Sir))?$',eat=false},{id='second',pattern='^hi',eat=true}}} end"),Error))
        || !TestTrue(TEXT("VM forwards alias list"),VM.Step(Empty,Empty,Out,Error)))return false;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if(!TestTrue(TEXT("Registered output available"),Out->TryGetArrayField(TEXT("chat_aliases"),Rows))
        || !TestTrue(TEXT("Native patterns are validated"),ACEPluginChatAliases::Parse(*Rows,Plugin.ChatAliases,Error)))return false;
    uint32 Serial=0;
    TestTrue(TEXT("Any matching eat rule consumes manual input"),ACEPluginChatAliases::QueueMatches(Plugin,TEXT("Hi Bob"),Serial));
    if(!TestEqual(TEXT("Both matching aliases are queued"),Plugin.PluginEvents.Num(),2))return false;
    const auto First=Plugin.PluginEvents[0]->AsObject();
    TestEqual(TEXT("First rule retained"),First->GetStringField(TEXT("id")),FString(TEXT("first")));
    TestEqual(TEXT("Second rule retained"),Plugin.PluginEvents[1]->AsObject()->GetStringField(TEXT("id")),FString(TEXT("second")));
    const auto Captures=First->GetObjectField(TEXT("captures"));
    TestEqual(TEXT("Full match"),Captures->GetStringField(TEXT("0")),FString(TEXT("Hi Bob")));
    TestEqual(TEXT("Named capture preserves original case"),Captures->GetStringField(TEXT("name")),FString(TEXT("Bob")));
    TestEqual(TEXT("Numbered capture"),Captures->GetStringField(TEXT("1")),FString(TEXT("Bob")));
    TestTrue(TEXT("Unmatched optional named capture is an empty string"),Captures->HasField(TEXT("title"))&&Captures->GetStringField(TEXT("title")).IsEmpty());
    TArray<TSharedPtr<FJsonValue>> Invalid=*Rows;
    Invalid.Add((*Rows)[0]);
    TestFalse(TEXT("Duplicate rule IDs rejected"),ACEPluginChatAliases::Parse(Invalid,Plugin.ChatAliases,Error));
    TestEqual(TEXT("Parse failure preserves prior rules"),Plugin.ChatAliases.Num(),2);
    while(Plugin.PluginEvents.Num()<63)Plugin.PluginEvents.Add(MakeShared<FJsonValueObject>(Empty));
    TestFalse(TEXT("Insufficient capacity leaves chat untouched"),ACEPluginChatAliases::QueueMatches(Plugin,TEXT("Hi Bob"),Serial));
    TestEqual(TEXT("Overflow cannot queue half a submission"),Plugin.PluginEvents.Num(),63);
    Plugin.PluginEvents.Reset();
    Plugin.ChatAliases[1].Eat=false;
    TestFalse(TEXT("Non-eating aliases preserve chat"),ACEPluginChatAliases::QueueMatches(Plugin,TEXT("Hi Bob"),Serial));
    TestEqual(TEXT("Non-eating aliases still dispatch"),Plugin.PluginEvents.Num(),2);
    Plugin.Permissions.Remove(TEXT("commands"));
    TestFalse(TEXT("Revoked permissions prevent interception"),ACEPluginChatAliases::QueueMatches(Plugin,TEXT("Hi Bob"),Serial));
    TestEqual(TEXT("No delivery after permission loss"),Plugin.PluginEvents.Num(),2);
    return true;
}
#endif
