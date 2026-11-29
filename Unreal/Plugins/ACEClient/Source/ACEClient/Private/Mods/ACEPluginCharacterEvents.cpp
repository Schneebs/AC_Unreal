#include "Mods/ACEPluginCharacterEvents.h"
#include "Mods/ACEPluginSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "Engine/GameInstance.h"

namespace ACEPluginCharacterEvents
{
    DECLARE_MULTICAST_DELEGATE_FourParams(FSignal,FACESession&,EPhase,const FString&,int32);
    static FSignal Signal;

    void Emit(FACESession& Source,EPhase Phase,const FString& Text,int32 Id)
    {
        Signal.Broadcast(Source,Phase,Text,Id);
    }

    void ObserveSystemLine(FACESession& Source,const FString& Text)
    {
        if(Text.StartsWith(TEXT("You've lost "),ESearchCase::CaseSensitive))
            Emit(Source,EPhase::DeathItems,Text.RightChop(12));
        else if(Text.StartsWith(TEXT("You have retained all your items."),ESearchCase::CaseSensitive)
            ||Text.StartsWith(TEXT("You are enveloped in a feeling of warmth"),ESearchCase::CaseSensitive))
            Emit(Source,EPhase::DeathItems);
    }

    // One observer per game instance. Only receive signals from its own AC session.
    struct FEntry
    {
        TWeakPtr<FACESession> Session;
        int32 Id=0;
        FString Name;
        FString DeathMessage;
        bool Described=false,InWorld=false,Completed=false;
    };

    void Bind(UACEPluginSubsystem& Host,FDeliver Deliver)
    {
        auto Entry=MakeShared<FEntry>();
        Signal.AddWeakLambda(&Host,[&Host,Entry,Deliver=MoveTemp(Deliver)](FACESession& Source,EPhase Phase,const FString& Text,int32 Id)
        {
            auto* Client=Host.GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
            const auto Session=Client->GetSession();
            if(Session.Get()!=&Source)return;
            if(Phase==EPhase::Enter)
            {
                Host.LoginQueue.Enter();
                *Entry=FEntry{};
                Entry->Session=Session;Entry->Id=Id;Entry->Name=Text;
                for(auto& P:Host.Plugins)
                    P->PluginEvents.RemoveAll([](const auto& V){return V->AsObject()->GetStringField(TEXT("type"))==TEXT("character_event");});
                return;
            }
            if(Entry->Session.Pin()!=Session || !Entry->Id)return;
            if(Phase==EPhase::Materialize){Host.LoginQueue.Materialize();return;}
            if(Phase==EPhase::Logoff)Host.LoginQueue.Logoff();
            auto Send=[&](const TCHAR* Event,bool DuringLogin)
            {
                for(const auto& P:Host.Plugins)
                {
                    if(!P->Enabled || !P->Companion || P->Api<2 || !P->Permissions.Contains(TEXT("data"))
                        || !P->SnapshotFields.Contains(TEXT("character_events")))continue;
                    if(!DuringLogin && (!P->Running || P->VMSession.Pin()!=Session || P->Player!=Entry->Id))continue;
                    auto E=MakeShared<FJsonObject>();
                    E->SetStringField(TEXT("type"),TEXT("character_event"));
                    E->SetStringField(TEXT("event"),Event);
                    E->SetNumberField(TEXT("player"),uint32(Entry->Id));
                    E->SetStringField(TEXT("name"),Entry->Name);
                    if(Phase==EPhase::DeathItems)
                    {
                        E->SetStringField(TEXT("deathmessage"),Entry->DeathMessage);
                        E->SetStringField(TEXT("droppeditems"),Text);
                    }
                    Deliver(*P,E);
                }
            };
            switch(Phase)
            {
            case EPhase::Description:
                if(!Entry->Described){Entry->Described=true;Send(TEXT("Login"),true);}
                break;
            case EPhase::InWorld: Entry->InWorld=true;break;
            case EPhase::Logoff: Send(TEXT("Logout"),false);break;
            case EPhase::Victim: Entry->DeathMessage=Text;break;
            case EPhase::DeathItems:
                if(!Entry->DeathMessage.IsEmpty()){Send(TEXT("CharacterDeath"),false);Entry->DeathMessage.Reset();}
                break;
            default:break;
            }
            if(Entry->Described && Entry->InWorld && !Entry->Completed)
            {
                Entry->Completed=true;
                Send(TEXT("LoginComplete"),true);
            }
        });
    }

    void Unbind(UACEPluginSubsystem& Host){Signal.RemoveAll(&Host);}
}
