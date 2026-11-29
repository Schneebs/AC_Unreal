#include "ACEPluginChatAliases.h"
#include "ACEClientSubsystem.h"
#include "ACEVTRegex.h"
#include "Mods/ACEPluginSubsystem.h"
#include "Engine/GameInstance.h"

bool ACEPluginChatAliases::Allowed(const FACEClientPlugin& Plugin)
{
    return Plugin.Companion && Plugin.Permissions.Contains(TEXT("commands")) && Plugin.Permissions.Contains(TEXT("chat_filter"));
}

bool ACEPluginChatAliases::Parse(const TArray<TSharedPtr<FJsonValue>>& Rows,TArray<FACEPluginChatAlias>& Out,FString& Error)
{
    if(Rows.Num()>32){Error=TEXT("chat_aliases accepts up to 32 rules");return false;}
    TArray<FACEPluginChatAlias> Result;
    TSet<FString> Ids;
    for(const auto& Value:Rows)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FACEPluginChatAlias Alias;
        if(!Value || !Value->TryGetObject(Row) || !(*Row)->TryGetStringField(TEXT("id"),Alias.Id) ||
            Alias.Id.IsEmpty() || Alias.Id.Len()>64 || Ids.Contains(Alias.Id) ||
            !(*Row)->TryGetStringField(TEXT("pattern"),Alias.Pattern) || Alias.Pattern.Len()>256 ||
            !(*Row)->TryGetBoolField(TEXT("eat"),Alias.Eat))
        {Error=TEXT("Invalid chat alias id, pattern or eat flag");return false;}
        Alias.Pattern=TEXT("(?i)")+Alias.Pattern;
        if(!ACEVTRegex::Validate(Alias.Pattern,Error))return false;
        Ids.Add(Alias.Id);
        Result.Add(MoveTemp(Alias));
    }
    Out=MoveTemp(Result);
    return true;
}

bool ACEPluginChatAliases::QueueMatches(FACEClientPlugin& Plugin,const FString& Text,uint32& Serial)
{
    if(!Allowed(Plugin) || Plugin.ChatAliases.IsEmpty() || Text.IsEmpty() || Text.Len()>1024 || Plugin.PluginEvents.Num()>=64)return false;
    // Reserve a whole submission before consuming its original line. A full event
    // queue or oversized set of overlapping captures leaves it available to chat.
    TArray<TSharedPtr<FJsonObject>> Matches;
    bool Eat=false;
    int32 PayloadChars=0;
    for(const FACEPluginChatAlias& Alias:Plugin.ChatAliases)
    {
        FString Error;
        ACEVTRegex::FCaptures Captures;
        if(!ACEVTRegex::Match(Alias.Pattern,Text,Captures,Error,true))continue;
        if(Matches.Num()+Plugin.PluginEvents.Num()>=64)return false;
        auto Groups=MakeShared<FJsonObject>();
        PayloadChars+=Text.Len()+Alias.Id.Len();
        for(const auto& Capture:Captures)
        {
            PayloadChars+=Capture.Key.Len()+Capture.Value.Len();
            Groups->SetStringField(Capture.Key,Capture.Value);
        }
        if(PayloadChars>8192)return false;
        auto Event=MakeShared<FJsonObject>();
        Event->SetStringField(TEXT("id"),Alias.Id);
        Event->SetStringField(TEXT("type"),TEXT("alias"));
        Event->SetStringField(TEXT("text"),Text);
        Event->SetObjectField(TEXT("captures"),Groups);
        Matches.Add(Event);
        Eat|=Alias.Eat;
    }
    for(const auto& Event:Matches)
    {
        Event->SetNumberField(TEXT("serial"),++Serial);
        Plugin.PluginEvents.Add(MakeShared<FJsonValueObject>(Event));
    }
    if(!Matches.IsEmpty())Plugin.NextDecision=0;
    return Eat;
}

bool UACEPluginSubsystem::InterceptManualChat(const FString& Text)
{
    auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    if(!Client || Client->GetSessionState()!=EACESessionState::InWorld)return false;
    bool Eat=false;
    for(const auto& P:Plugins)
        if(P->Running && P->Enabled && P->VMSession.Pin()==Client->GetSession() && P->Player==Client->GetPlayerGuid() && P->Server==Client->GetServerName())
            Eat|=ACEPluginChatAliases::QueueMatches(*P,Text,PluginEventSerial);
    return Eat;
}

