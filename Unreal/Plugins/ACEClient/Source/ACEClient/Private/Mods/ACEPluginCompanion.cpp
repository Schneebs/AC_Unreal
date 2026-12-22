#include "ACEPluginQuests.h"
#include "ACEVTObjectClass.h"
#include "ACEEquipmentRules.h"
#include "ACEPluginEquipment.h"
#include "ACEItemTools.h"
#include "ACEPluginTradeAcceptance.h"
#include "ACEPluginChatAliases.h"
#include "Mods/ACEPluginPresentation.h"
#include "Mods/ACEPluginSubsystem.h"
#include "ACEPluginVM.h"
#include "Mods/ACEPluginFiles.h"
#include "ACEClientChatCommands.h"
#include "ACEWaypoint.h"
#include "ACEClientSubsystem.h"
#include "ACECharacterOptions.h"
#include "ACEPlayerController.h"
#include "UI/ACEUIGameplayBinder.h"
#include "ACEDatSubsystem.h"
#include "ACEWorldPresenterComponent.h"
#include "ACEWorldEntityActor.h"
#include "ACESession.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "ProceduralMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
namespace ACEPluginCompanionPrivate
{
    // Callers use explicit local S/N declarations: a unity translation unit
    // can also contain the automation host's identically named helpers.
    FString S(const TSharedPtr<FJsonObject>& O,const TCHAR* Key)
    {FString V;if(O)O->TryGetStringField(Key,V);return V;}
    double N(const TSharedPtr<FJsonObject>& O,const TCHAR* Key)
    {double V=0;if(O)O->TryGetNumberField(Key,V);return FMath::IsFinite(V)?V:0;}
    int32 Id(const TSharedPtr<FJsonObject>& O,const TCHAR* Key)
    {const double V=N(O,Key);return V>0&&V<=MAX_uint32&&V==FMath::FloorToDouble(V)?int32(uint32(V)):0;}
    FString Encode(const TSharedPtr<FJsonObject>& O)
    {FString Text;FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text));return Text;}
    bool List(const TSharedPtr<FJsonObject>& O,const TCHAR* Key,int32 Max,const TArray<TSharedPtr<FJsonValue>>*& Out)
    {return O->TryGetArrayField(Key,Out)&&Out->Num()<=Max;}
    bool SameArea(const FACEPosition& A,const FACEPosition& B)
    {return A.IsValid()&&B.IsValid()&&((uint32(A.CellId)>>16)==(uint32(B.CellId)>>16)||((uint32(A.CellId)&65535)<256&&(uint32(B.CellId)&65535)<256));}
    TSharedPtr<FJsonObject> Position(const FACEPosition& P)
    {auto O=MakeShared<FJsonObject>();O->SetNumberField(TEXT("cell"),uint32(P.CellId));O->SetNumberField(TEXT("x"),P.Location.X);O->SetNumberField(TEXT("y"),P.Location.Y);O->SetNumberField(TEXT("z"),P.Location.Z);return O;}
    void Event(TArray<TSharedPtr<FJsonValue>>& Queue,const TSharedPtr<FJsonObject>& O,uint32 Serial)
    {O->SetNumberField(TEXT("serial"),Serial);if(Queue.Num()>=64)Queue.RemoveAt(0);Queue.Add(MakeShared<FJsonValueObject>(O));}
    bool Color(const FString& Name,FLinearColor& Out)
    {
        static const TMap<FString,FLinearColor> Colors={{TEXT("green"),FLinearColor(.15f,1,.3f)},{TEXT("yellow"),FLinearColor(1,.8f,.1f)},
            {TEXT("red"),FLinearColor(1,.15f,.1f)},{TEXT("blue"),FLinearColor(.15f,.6f,1)},{TEXT("white"),FLinearColor::White},{TEXT("purple"),FLinearColor(.8f,.3f,1)}};
        if(const auto* C=Colors.Find(Name)){Out=*C;return true;}return false;
    }
}
} // anonymous namespace

void UACEPluginSubsystem::UpdateCompanionChatContext()
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    const int32 Player=(C->GetSessionState()==EACESessionState::InWorld||C->GetSessionState()==EACESessionState::EnteringWorld)?C->GetPlayerGuid():0;
    if(PluginChatSession.Pin()!=C->GetSession()||PluginChatPlayer!=Player||PluginChatServer!=C->GetServerName())
    {
        PluginChatEvents.Reset();PluginChatTextBytes=0;PluginChatContextStartSerial=PluginChatSerial;
        // Logging back into the same character can reuse the session object.
        // Abandoned pages belong to the old login, not this reader's backlog.
        for(const auto& P:Plugins){P->ChatCursor=PluginChatContextStartSerial;P->ChatFilters.Reset();P->ChatInbox.Empty();P->ChatInboxBytes=0;P->ChatInboxDropped=0;}
        PluginChatSession=C->GetSession();PluginChatPlayer=Player;PluginChatServer=C->GetServerName();
    }
}

void UACEPluginSubsystem::ObservePluginChat(const FString& Text,const FString& Sender,int32 Type)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    UpdateCompanionChatContext();
    if(!PluginChatPlayer)return;
    const bool LuaReaders=Plugins.ContainsByPredicate([](const auto& P){return P->HasPresentation()&&P->Enabled&&P->Permissions.Contains(TEXT("chat"));});
#if PLATFORM_WINDOWS
    if(!LuaReaders&&!HasDecalHost())return;
#else
    if(!LuaReaders)return;
#endif
    // Subscribe to the client feed at initialization, before its first world
    // maintenance tick. This is independent of UCM, appraisals and UI filters.
    FString Line=Text;
    if((Type==ACEChatMessageType::Tell || Type==ACEChatMessageType::AdminTell) && !Sender.IsEmpty())
        Line=FString::Printf(TEXT("%s tells you, \"%s\""),*Sender,*Text);
    else if(Type==ACEChatMessageType::Speech&&!Sender.IsEmpty())Line=Sender.Equals(TEXT("You"),ESearchCase::IgnoreCase)?FString::Printf(TEXT("You say, \"%s\""),*Text):FString::Printf(TEXT("%s says, \"%s\""),*Sender,*Text);
    else if(Type==ACEChatMessageType::Emote&&!Sender.IsEmpty())Line=Sender+TEXT(" ")+Text;
#if PLATFORM_WINDOWS
    if(HasDecalHost())
    {
        if(Type==ACEChatMessageType::Spellcasting&&!Sender.IsEmpty())
        {
            // Decal plugins match the retail first-person incantation to the DAT spell words.
            const auto Session=PluginChatSession.Pin();
            const bool Self=Sender.Equals(TEXT("You"),ESearchCase::IgnoreCase)
                ||(Session&&Sender.Equals(Session->GetPlayerName(),ESearchCase::IgnoreCase));
            ForwardDecalChat(Self?FString::Printf(TEXT("You say, \"%s\""),*Text)
                :FString::Printf(TEXT("%s says, \"%s\""),*Sender,*Text),Type);
        }
        else ForwardDecalChat(Line,Type);
    }
    if(!LuaReaders)return;
#endif
    Line=Line.Left(4096);const FString Raw=Text.Left(4096),Speaker=Sender.Left(256);
    const int32 Bytes=FTCHARToUTF8(*Line).Length()+FTCHARToUTF8(*Raw).Length()+FTCHARToUTF8(*Speaker).Length();
    auto E=MakeShared<FJsonObject>();E->SetNumberField(TEXT("serial"),++PluginChatSerial);E->SetStringField(TEXT("text"),Line);
    E->SetStringField(TEXT("raw_text"),Raw);E->SetStringField(TEXT("sender"),Speaker);E->SetNumberField(TEXT("color"),Type);E->SetNumberField(TEXT("time"),FPlatformTime::Seconds());
    E->SetStringField(TEXT("sender_type"),PluginChatSenderType(Sender));E->SetNumberField(TEXT("chat_type"),Type);
    // Receive bursts independently of Lua's callback budget. A deque avoids
    // shifting thousands of JSON references on every message once full.
    while(!PluginChatEvents.IsEmpty()&&(PluginChatEvents.Num()>=ACEPluginChatLimits::RetainedEvents
        ||PluginChatTextBytes+Bytes>ACEPluginChatLimits::RetainedTextBytes))
    {PluginChatTextBytes-=PluginChatEvents.First().TextBytes;PluginChatEvents.PopFirst();}
    PluginChatEvents.EmplaceLast(FACEPluginChatEvent{PluginChatSerial,Bytes,MakeShared<FJsonValueObject>(E)});
    PluginChatTextBytes+=Bytes;
    for(const auto& P:Plugins)if(P->Enabled&&P->Running&&P->SelectiveChat&&P->Permissions.Contains(TEXT("chat")))DeliverPluginChat(*P,PluginChatEvents.Last());
}

void UACEPluginSubsystem::DeliverPluginChat(FACEClientPlugin& P,const FACEPluginChatEvent& Event)
{
    const auto E=Event.Value->AsObject();
    if(!P.ChatSubscriptions.ContainsByPredicate([&](const auto& F){return MatchesPluginChat(F,E->GetStringField(TEXT("raw_text")),E->GetStringField(TEXT("sender")),int32(E->GetNumberField(TEXT("color"))),E->GetStringField(TEXT("sender_type")));}))return;
    while(!P.ChatInbox.IsEmpty()&&(P.ChatInbox.Num()>=2048||P.ChatInboxBytes+Event.TextBytes>2*1024*1024))
    {P.ChatInboxBytes-=P.ChatInbox.First().TextBytes;P.ChatInbox.PopFirst();++P.ChatInboxDropped;}
    P.ChatInbox.EmplaceLast(Event);P.ChatInboxBytes+=Event.TextBytes;
}

bool UACEPluginSubsystem::StartCompanion(FACEClientPlugin& P, bool bReload)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    if(!P.Enabled||C->GetSessionState()!=EACESessionState::InWorld||!C->GetPlayerGuid())
    {Notice=TEXT("Enable this companion and enter the world first.");return false;}
    if (P.Running && !bReload) return true;
    if (bReload && (!P.Running || P.VMSession.Pin() != C->GetSession() || P.Player != C->GetPlayerGuid() || P.Server != C->GetServerName()))
    { Notice = TEXT("Start the companion on this character before reloading it."); return false; }
    if (P.Api >= 2 && !ValidatePublicProfile(P.Profile))
    {
        Notice = TEXT("Invalid public profile structures");
        if (!bReload) { P.CompanionStopped = true; P.Status = Notice; }
        return false;
    }
    if(!bReload && !InitializePluginState(P)){P.CompanionStopped=true;return false;}
    FString Source,Error;auto VM=MakeShared<FACEPluginVM>(GetGameInstance()->GetSubsystem<UACEDatSubsystem>());
    if(!ACEPluginFiles::LoadMainLua(P.Directory,Source,Error,FACEPluginVM::CompanionSourceLimit)||!VM->Load(Source,Error,FString(),FACEPluginVM::CompanionSourceLimit))
    {
        Notice = TEXT("Script load failed: ") + Error;
        if (!bReload) { P.CompanionStopped = true; P.Status = Notice; }
        return false;
    }
    if (bReload)
    {
        FlushPluginState(P);
        if (P.StateDirty) { Notice = P.CompanionError; return false; }
        StopCompanion(P, TEXT("Reloading"));
    }
    P.ProfessorSession.Reset();P.ProfessorUntil=0;
    P.VM=VM;P.VMSession=C->GetSession();P.Player=C->GetPlayerGuid();P.Server=C->GetServerName();
    P.Running=true;P.CompanionStopped=false;P.NextDecision=0;P.NextCommand=0;P.NextStateSave=FPlatformTime::Seconds()+5;
    // Start with events received since entering this character, not a previous login.
    P.Status=TEXT("Running");P.CompanionError.Empty();return true;
}

bool UACEPluginSubsystem::InitializePluginState(FACEClientPlugin& P)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    UpdateCompanionChatContext();
    const bool NewCharacter=P.VMSession.Pin()!=C->GetSession()||P.Player!=C->GetPlayerGuid()||P.Server!=C->GetServerName();
    FlushPluginState(P);
    if(P.StateDirty){Notice=P.CompanionError;return false;}
    const FString Character=FString::Printf(TEXT("%s_%08X"),*FMD5::HashAnsiString(*C->GetServerName()),uint32(C->GetPlayerGuid()));
    P.StatePath=UserDirectory()/TEXT("State")/P.Id/(Character+TEXT(".json"));P.SavedState=MakeShared<FJsonObject>();
    if(P.Permissions.Contains(TEXT("state"))&&IFileManager::Get().FileExists(*P.StatePath))
    {
        FString Text;TSharedPtr<FJsonObject> Loaded;
        if(IFileManager::Get().FileSize(*P.StatePath)>65536||!FFileHelper::LoadFileToString(Text,*P.StatePath)||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Loaded))
        {P.Status=TEXT("Cannot read saved state; original file preserved");return false;}
        P.SavedState=Loaded;
    }
    if(NewCharacter){P.ChatCursor=FMath::Max(P.ChatCursor,P.ChatHistory?PluginChatContextStartSerial:PluginChatSerial);P.Presentation.Reset();P.ChatFilters.Reset();P.ChatAliases.Reset();
        P.PluginEvents.RemoveAll([](const auto& V){return V->AsObject()->GetStringField(TEXT("type"))==TEXT("alias");});}
    if(!P.ChatHistory)P.ChatCursor=PluginChatSerial;
    if(P.SelectiveChat)
    {
        P.ChatInbox.Empty();P.ChatInboxBytes=0;P.ChatInboxDropped=0;
        if(P.ChatHistory)for(const auto& E:PluginChatEvents)if(E.Serial>P.ChatCursor)DeliverPluginChat(P,E);
    }
    P.NextStateSave=FPlatformTime::Seconds()+5;
    return true;
}

void UACEPluginSubsystem::FlushPluginState(FACEClientPlugin& P)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    if(!P.StateDirty||!P.SavedState||P.StatePath.IsEmpty())return;
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(P.StatePath),true);
    const FString Temp=P.StatePath+TEXT(".tmp");
    if(FFileHelper::SaveStringToFile(Encode(P.SavedState),*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
        &&IFileManager::Get().Move(*P.StatePath,*Temp,true,true))P.StateDirty=false;
    else P.CompanionError=TEXT("Could not save plugin state; will retry");
}

void UACEPluginSubsystem::StopCompanion(FACEClientPlugin& P,const FString& Reason)
{
    if(!P.MetaViews.IsEmpty()){P.MetaViews.Reset();++P.MetaViewRevision;}
    RetailMotion.Clear(P.Id);
    if(P.Permissions.Contains(TEXT("confirm")))if(auto Session=P.VMSession.Pin())Session->CancelPreparedConfirmation();
    if(P.Provides.Contains(TEXT("quest_tracker")))ACEPluginQuests::Reset(GetGameInstance());
    ResetClientMessaging(P);
    if(P.RouteStyle.Active){P.RouteStyle={};RouteRebuiltAt=0;}
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    P.PortalNavigationUntil = 0;
    FlushPluginState(P);P.Running=false;P.CompanionStopped=true;P.VM.Reset();
    P.SuspendWorldRendering=0;P.PublishedGlobals.Reset();P.PublishedGlobalsRevision=P.PendingGlobalsRevision=0;P.UCMExpressionEngine=P.UCMGearObserver=false;
    if(SuspendedWorldViewport.IsValid())UpdateWorldRendering();
    P.ChatInbox.Empty();P.ChatInboxBytes=0;P.ChatInboxDropped=0;
    P.HudText.Reset();
    P.Terrain={};P.Markers.Reset();P.WorldPlates.Reset();++P.WorldPlateRevision;P.PanelRows.Reset();P.Views.Reset();P.PluginEvents.Reset();P.ChatAliases.Reset();P.ChatFilters.Reset();++P.PanelRevision;P.Status=Reason+(P.StateDirty?TEXT("; ")+P.CompanionError:FString());
    // Observational plugin lifecycle never cancels UCM movement, casts or attacks.
}

TSharedPtr<FJsonObject> UACEPluginSubsystem::CompanionSnapshot(FACEClientPlugin& P)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginObserverSnapshot);
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();auto Out=MakeShared<FJsonObject>();
    FACEPosition Player=C->GetPlayerPosition();if(auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController()))PC->TryGetLocallyPredictedPosition(Player);
    if(P.SnapshotFields.Contains(TEXT("vendor_info")) && P.Permissions.Contains(TEXT("data")) && P.Permissions.Contains(TEXT("inventory")))
    {
        auto Info=MakeShared<FJsonObject>();
        const auto Session=C->GetSession();const int32 Id=C->GetOpenVendorGuid();
        Info->SetNumberField(TEXT("id"),uint32(Id));
        FACEWorldObject Vendor;
        if(Session && Id && C->GetWorldObject(Id,Vendor))
        {
            Info->SetStringField(TEXT("name"),Vendor.Name);
            Info->SetNumberField(TEXT("buy_rate"),Session->GetVendorBuyRate());Info->SetNumberField(TEXT("sell_rate"),Session->GetVendorSellRate());
            Info->SetNumberField(TEXT("funds"),Session->GetVendorPurchaseFunds());
            Info->SetBoolField(TEXT("pyreals"),Session->VendorUsesPyreals());
        }
        Out->SetObjectField(TEXT("vendor_info"),Info);
    }
    if(P.SnapshotFields.Contains(TEXT("character_events")) && P.Permissions.Contains(TEXT("data")))
        Out->SetBoolField(TEXT("character_events"),true);
    if(P.WantsSnapshotField(TEXT("trade")) && P.Permissions.Contains(TEXT("inventory")))
    {
        const int32 Partner=C->GetTradePartnerGuid();
        FACEWorldObject Other;
        if(Partner && C->GetSession() && C->GetSession()->GetTradeStamp()!=0 && C->GetWorldObject(Partner,Other))
        {
            auto Trade=MakeShared<FJsonObject>();
            Trade->SetNumberField(TEXT("partner"),uint32(Partner));
            Trade->SetNumberField(TEXT("stamp"),C->GetSession()->GetTradeStamp());
            Trade->SetStringField(TEXT("name"),Other.Name);
            Trade->SetBoolField(TEXT("accepted"),C->HasAcceptedTrade());
            Trade->SetBoolField(TEXT("partner_accepted"),C->HasPartnerAcceptedTrade());
            const FString Token=ACEPluginTradeAcceptance::OfferToken(*C);
            if(!Token.IsEmpty())Trade->SetStringField(TEXT("offer_token"),Token);
            TArray<TSharedPtr<FJsonValue>> Offered;
            for(int32 Id:C->GetTradeSelfItems())Offered.Add(MakeShared<FJsonValueNumber>(uint32(Id)));
            Trade->SetArrayField(TEXT("offered"),Offered);
            Out->SetObjectField(TEXT("trade"),Trade);
        }
    }
    if(P.WantsSnapshotField(TEXT("world_plate_limit")))
        Out->SetNumberField(TEXT("world_plate_limit"),ACEPluginWorldPlate::MaxPerPlugin);
    if(P.WantsSnapshotField(TEXT("vitae_penalty")))
    {
        float Multiplier=1.f;
        C->TryGetVitaeMultiplier(Multiplier);
        Out->SetNumberField(TEXT("vitae_penalty"),FMath::Clamp(100-FMath::RoundToInt(Multiplier*100.f),0,100));
    }
    if (P.SnapshotFields.Contains(TEXT("character_names")))
    {
        TArray<TSharedPtr<FJsonValue>> Names;
        if(const auto Session=C->GetSession())for(const auto& Character:Session->GetAvailableCharactersAlphabetically())
            Names.Add(MakeShared<FJsonValueString>(Character.Name));
        Out->SetArrayField(TEXT("character_names"), Names);
    }
    if (P.WantsSnapshotField(TEXT("xp_meter")))
    {
        const auto& Vitals = C->GetPlayerVitalsView();
        auto Meter = MakeShared<FJsonObject>();
        Meter->SetNumberField(TEXT("xp"), Vitals.ExperienceEarned);
        Meter->SetNumberField(TEXT("lum"), Vitals.LuminanceEarned);
        Out->SetObjectField(TEXT("xp_meter"), Meter);
    }
    if (P.Companion && P.SelectiveSnapshot && P.WantsSnapshotField(TEXT("retail_motion"))) RetailMotion.Snapshot(P.Id,Out);
    if (P.WantsSnapshotField(TEXT("inventory_busy_state"))) Out->SetNumberField(TEXT("inventory_busy_state"),C->GetSession()?C->GetSession()->GetRetailInventoryBusyState():0);
    if (P.WantsSnapshotField(TEXT("is_casting")))
        Out->SetBoolField(TEXT("is_casting"),C->GetSession() && C->GetSession()->IsPlayerCasting());
    if (P.WantsSnapshotField(TEXT("portal_year_ticks")) && C->HasGameTime())
        Out->SetNumberField(TEXT("portal_year_ticks"), C->GetGameTimeTicks());
    if (P.WantsSnapshotField(TEXT("teleport_sequence")))
        Out->SetNumberField(TEXT("teleport_sequence"), C->GetTeleportSeq());
    if(P.WantsSnapshotField(TEXT("is_portaling")))
    {
        const auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        Out->SetBoolField(TEXT("is_portaling"),C->GetSessionState()!=EACESessionState::InWorld
            || C->IsInPortalSpace() || (PC && PC->IsWorldTransitionActive()));
    }
    if(P.WantsSnapshotField(TEXT("clock_parts")))
    {
        auto Clock=MakeShared<FJsonObject>();
        const FDateTime Utc=FDateTime::UtcNow();
        const int32 LocalOffset=FMath::RoundToInt((FDateTime::Now()-Utc).GetTotalMinutes());
        auto Add=[&](const TCHAR* Key,const FDateTime& Date,int32 Offset)
        {
            auto Parts=MakeShared<FJsonObject>();
            Parts->SetNumberField(TEXT("year"),Date.GetYear());
            Parts->SetNumberField(TEXT("month"),Date.GetMonth());
            Parts->SetNumberField(TEXT("day"),Date.GetDay());
            Parts->SetNumberField(TEXT("weekday"),int32(Date.GetDayOfWeek()));
            Parts->SetNumberField(TEXT("hour"),Date.GetHour());
            Parts->SetNumberField(TEXT("minute"),Date.GetMinute());
            Parts->SetNumberField(TEXT("second"),Date.GetSecond());
            Parts->SetNumberField(TEXT("fraction"),Date.GetTicks()%ETimespan::TicksPerSecond);
            Parts->SetNumberField(TEXT("offset_minutes"),Offset);
            Clock->SetObjectField(Key,Parts);
        };
        Add(TEXT("utc"),Utc,0);
        Add(TEXT("local"),Utc+FTimespan::FromMinutes(LocalOffset),LocalOffset);
        Out->SetObjectField(TEXT("clock_parts"),Clock);
    }
    Out->SetNumberField(TEXT("api"),P.Api);Out->SetNumberField(TEXT("unix_time"),FDateTime::UtcNow().ToUnixTimestamp());Out->SetNumberField(TEXT("time"),FPlatformTime::Seconds());Out->SetNumberField(TEXT("player"),uint32(C->GetPlayerGuid()));Out->SetStringField(TEXT("server"),C->GetServerName());
    if(P.WantsSnapshotField(TEXT("waypoint_target")) && P.Permissions.Contains(TEXT("waypoint")))
    {
        FVector2D Coordinates;uint32 Dungeon=0;
        auto Target=MakeShared<FJsonObject>();
        if(GetWaypoint(Coordinates,Dungeon))
        {
            Target->SetNumberField(TEXT("ew"),Coordinates.X);
            Target->SetNumberField(TEXT("ns"),Coordinates.Y);
        }
        Out->SetObjectField(TEXT("waypoint_target"),Target);
    }
    if(P.WantsSnapshotField(TEXT("waypoint_arrow_visible")) && P.Permissions.Contains(TEXT("waypoint")))
        Out->SetBoolField(TEXT("waypoint_arrow_visible"),WaypointOption(TEXT("arrow")));
    if(P.WantsSnapshotField(TEXT("enlightenment_dialogs")) && C->GetSession())
    {
        TArray<TSharedPtr<FJsonValue>> Dialogs;
        for(const auto& Dialog:C->GetSession()->GetConfirmations())
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("type"),Dialog.Type);
            Row->SetNumberField(TEXT("context"),Dialog.Context);
            Row->SetStringField(TEXT("prompt"),Dialog.Prompt);
            Dialogs.Add(MakeShared<FJsonValueObject>(Row));
        }
        Out->SetArrayField(TEXT("enlightenment_dialogs"),Dialogs);
    }
    Out->SetObjectField(TEXT("position"),Position(Player));Out->SetNumberField(TEXT("selected"),uint32(C->GetSelectedObject().Guid));
    const auto& V=C->GetPlayerVitalsView();Out->SetNumberField(TEXT("health"),V.Health);Out->SetNumberField(TEXT("max_health"),V.MaxHealth);
    Out->SetNumberField(TEXT("mana"),V.Mana);Out->SetNumberField(TEXT("max_mana"),V.MaxMana);Out->SetNumberField(TEXT("stamina"),V.Stamina);Out->SetNumberField(TEXT("max_stamina"),V.MaxStamina);
    Out->SetObjectField(TEXT("state"),P.SavedState?P.SavedState:MakeShared<FJsonObject>());Out->SetStringField(TEXT("error"),P.CompanionError);P.CompanionError.Empty();
    Out->SetArrayField(TEXT("events"),P.PluginEvents);P.PluginEvents.Reset();
    TArray<TSharedPtr<FJsonValue>> Chat;
    if(P.Permissions.Contains(TEXT("chat")))
    {
        uint64 Dropped=0;int32 Bytes=0;
        if(P.SelectiveChat)
        {
            Dropped=P.ChatInboxDropped;P.ChatInboxDropped=0;
            while(!P.ChatInbox.IsEmpty()&&Chat.Num()<ACEPluginChatLimits::BatchEvents)
            {
                const auto E=P.ChatInbox.First();
                if(!Chat.IsEmpty()&&Bytes+E.TextBytes>ACEPluginChatLimits::BatchTextBytes)break;
                Chat.Add(E.Value);Bytes+=E.TextBytes;P.ChatCursor=E.Serial;P.ChatInboxBytes-=E.TextBytes;P.ChatInbox.PopFirst();
            }
            if(P.ChatInbox.IsEmpty())P.ChatCursor=PluginChatSerial;
        }
        else if(!PluginChatEvents.IsEmpty())
        {
            const uint64 First=PluginChatEvents.First().Serial;
            if(First>P.ChatCursor+1)Dropped=First-P.ChatCursor-1;
            // Serials are contiguous within this character's retained deque.
            // Index directly to this reader's cursor; do not rescan the backlog.
            const int32 Start=P.ChatCursor<First?0:int32(FMath::Min<uint64>(P.ChatCursor-First+1,PluginChatEvents.Num()));
            for(int32 I=Start;I<PluginChatEvents.Num()&&Chat.Num()<ACEPluginChatLimits::BatchEvents;++I)
            {
                const auto& E=PluginChatEvents[I];
                if(!Chat.IsEmpty()&&Bytes+E.TextBytes>ACEPluginChatLimits::BatchTextBytes)break;
                Chat.Add(E.Value);Bytes+=E.TextBytes;P.ChatCursor=E.Serial;
            }
        }
        const uint64 Pending=P.SelectiveChat?P.ChatInbox.Num():PluginChatSerial>P.ChatCursor?PluginChatSerial-P.ChatCursor:0;
        Out->SetBoolField(TEXT("chat_gap"),Dropped>0);Out->SetNumberField(TEXT("chat_dropped"),Dropped);
        Out->SetNumberField(TEXT("chat_serial"),P.ChatCursor);Out->SetNumberField(TEXT("chat_latest_serial"),PluginChatSerial);
        Out->SetNumberField(TEXT("chat_pending"),Pending);Out->SetBoolField(TEXT("chat_more"),Pending>0);
    }
    Out->SetArrayField(TEXT("chat_events"),Chat);
    // No inventory appraisals, spell indexing or visibility raycasts for companions.
    if(!P.WantsSnapshotField(TEXT("objects")) && !P.WantsSnapshotField(TEXT("objects_truncated"))){}
    else if(CompanionReadBatch && CompanionReadBatch->Objects)
    {
        Out->SetField(TEXT("objects"),CompanionReadBatch->Objects->Values[TEXT("objects")]);
        Out->SetBoolField(TEXT("objects_truncated"),CompanionReadBatch->Objects->GetBoolField(TEXT("objects_truncated")));
    }
    else
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginNearbyObjects);
        TArray<TPair<double,const FACEWorldObject*>> Nearby;
        if(auto Session=C->GetSession())for(const auto& Pair:Session->GetWorldObjects())
        {
            const auto& O=Pair.Value;if(O.Guid==C->GetPlayerGuid()||!O.IsSelectableWorldObject()||!SameArea(Player,O.Position))continue;
            const double D=FVector::DistSquared(Player.ToUnrealLocation(),O.Position.ToUnrealLocation());
            if(D<=FMath::Square(24000.))Nearby.Emplace(D,&O);
        }
        Nearby.Sort([](const auto& A,const auto& B){return A.Key==B.Key?uint32(A.Value->Guid)<uint32(B.Value->Guid):A.Key<B.Key;});
        TArray<TSharedPtr<FJsonValue>> Objects;
        Out->SetBoolField(TEXT("objects_truncated"),Nearby.Num()>512);
        const bool CurrentAppraisals=ObservedSession.Pin()==C->GetSession() && DataPlayer==C->GetPlayerGuid() && DataServer==C->GetServerName();
        for(int I=0;I<FMath::Min(Nearby.Num(),512);++I)
        {
            const auto& O=*Nearby[I].Value;auto Row=MakeShared<FJsonObject>();Row->SetNumberField(TEXT("id"),uint32(O.Guid));Row->SetStringField(TEXT("name"),O.Name.Left(256));
            Row->SetNumberField(TEXT("wcid"),O.WeenieClassId);Row->SetNumberField(TEXT("distance"),FMath::Sqrt(Nearby[I].Key)/100.);
            const auto* Appraisal=CurrentAppraisals?Appraisals.Find(O.Guid):nullptr;
            Row->SetBoolField(TEXT("identified"),Appraisal && Appraisal->bSuccess);
            if(O.bIsPlayer && O.MonarchGuid)
            {
                Row->SetNumberField(TEXT("monarch_id"),uint32(O.MonarchGuid));
                if(Appraisal && Appraisal->bSuccess)
                    if(const auto* Name=Appraisal->StringProperties.Find(11))
                        Row->SetStringField(TEXT("monarch_name"),Name->Left(78));
            }
            if(O.PetOwnerId && (O.ItemType&ACEItemType::Creature))
            {
                Row->SetBoolField(TEXT("pet"),true);
                Row->SetNumberField(TEXT("pet_owner_id"),uint32(O.PetOwnerId));
            }
            if(Appraisal && Appraisal->bSuccess)
            {
                const int32 Level=Appraisal->IntProperties.FindRef(25);
                if(Level>0)Row->SetNumberField(TEXT("level"),Level);
                if(const auto* Destination=Appraisal->StringProperties.Find(38))
                    Row->SetStringField(TEXT("portal_destination"),Destination->Left(78));
            }
            Row->SetBoolField(TEXT("monster"),O.IsAttackable()&&!O.bIsPlayer&&!O.PetOwnerId&&(O.ItemType&ACEItemType::Creature)&&!O.bDying);
            Row->SetStringField(TEXT("object_type"),ACEPluginWorldPlate::ObjectType(O));
            Row->SetNumberField(TEXT("object_class"),ACEVTObjectClass::Classify(O));
            Row->SetBoolField(TEXT("player"),O.bIsPlayer);Row->SetBoolField(TEXT("corpse"),O.IsCorpse());Row->SetBoolField(TEXT("dead"),O.bDying);
            Row->SetObjectField(TEXT("position"),Position(O.Position));Objects.Add(MakeShared<FJsonValueObject>(Row));
        }
        Out->SetArrayField(TEXT("objects"),Objects);
        if(CompanionReadBatch)
        {
            CompanionReadBatch->Objects=MakeShared<FJsonObject>();
            CompanionReadBatch->Objects->SetField(TEXT("objects"),Out->Values[TEXT("objects")]);
            CompanionReadBatch->Objects->SetBoolField(TEXT("objects_truncated"),Nearby.Num()>512);
        }
    }
    if (P.WantsSnapshotField(TEXT("inventory_busy")))
    {
        const auto Session = C->GetSession();
        Out->SetBoolField(TEXT("inventory_busy"), !Session || Session->IsUseBusy() || Session->IsCursorBusy());
    }
    if (P.WantsSnapshotField(TEXT("corpse_history")))
    {
        auto History = MakeShared<FJsonObject>();
        if (auto Session = C->GetSession())
            for (const auto& Pair : Session->GetWorldObjects())
                if (Pair.Value.IsCorpse())
                    History->SetBoolField(FString::Printf(TEXT("%u"), uint32(Pair.Key)), Pair.Value.bCorpseOpenedByPlayer);
        Out->SetObjectField(TEXT("corpse_history"), History);
    }
    if(P.WantsSnapshotField(TEXT("selection")) || P.WantsSnapshotField(TEXT("tracked_targets")) || P.WantsSnapshotField(TEXT("target_effects")))AddTargetDetails(Out);
    auto Peers=MakeShared<FJsonObject>();for(const auto& Other:Plugins){auto Info=MakeShared<FJsonObject>();Info->SetBoolField(TEXT("enabled"),Other->Enabled);Info->SetBoolField(TEXT("running"),Other->Running);Peers->SetObjectField(Other->Id,Info);}Out->SetObjectField(TEXT("plugins"),Peers);
    return Out;
}

static bool IsEnlightenmentQuestion(const FString& Prompt)
{
    return Prompt.Contains(TEXT("to enlighten?")) || Prompt.Contains(TEXT("to enlighten your character"))
        || Prompt.Contains(TEXT("to become enlightened")) || Prompt.Contains(TEXT("confirm your enlightenment"));
}

bool UACEPluginSubsystem::CompanionAction(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& A,FString& Error)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    const FString Kind=S(A,TEXT("action"));if(Kind.IsEmpty())return true;
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    if(!P.Enabled||!P.Running||C->GetSessionState()!=EACESessionState::InWorld||C->GetPlayerGuid()!=P.Player||C->GetServerName()!=P.Server)
    {Error=TEXT("Plugin is not active on this character");return false;}
    const bool MoveItem = Kind == TEXT("move_item");
    const bool TradeAction = Kind==TEXT("trade_offer") || Kind==TEXT("trade_split");
    const bool InventoryAction = Kind==TEXT("trade_accept") || TradeAction || MoveItem || Kind == TEXT("profile_equip") || Kind == TEXT("profile_unequip") || Kind == TEXT("equip_wand") || Kind == TEXT("close_container") || Kind == TEXT("split_stack") || Kind == TEXT("drop_item") || Kind == TEXT("use_item") || Kind == TEXT("give_item") || Kind == TEXT("give_amount") || Kind == TEXT("apply_item");
    const FString Permission=Kind==TEXT("cast_spell")?TEXT("cast"):Kind==TEXT("confirm_enlightenment")?TEXT("commands"):Kind==TEXT("allegiance")?TEXT("allegiance"):Kind==TEXT("player_option")?TEXT("player_options"):Kind==TEXT("fellowship")?TEXT("fellowship"):Kind==TEXT("spend_xp")?TEXT("spend_xp"):Kind==TEXT("combat_mode")?TEXT("combat"):InventoryAction?TEXT("inventory"):Kind==TEXT("identify")?TEXT("identify"):(Kind==TEXT("select")||Kind==TEXT("select_item")||Kind==TEXT("chatbox_paste"))?TEXT("ui"):Kind==TEXT("waypoint")?TEXT("waypoint"):(Kind==TEXT("command")||Kind==TEXT("set_meta_state")||Kind==TEXT("follow_player"))?TEXT("commands"):FString();
    if(Permission.IsEmpty()||!P.Permissions.Contains(Permission)){Error=TEXT("Companion action not permitted: ")+Kind;return false;}
    if(Kind==TEXT("cast_spell"))
    {
        const int32 Spell=Id(A,TEXT("spell")),Requested=Id(A,TEXT("target"));
        bool OnTarget=false,Projectile=false;
        uint32 Flags=0,Mask=0;
        int32 Resolved=0;
        auto* Dat=GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
        const auto Session=C->GetSession();
        const auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        if(!Session || !PC || !Dat || !A->HasTypedField<EJson::Boolean>(TEXT("on_target")) || !A->TryGetBoolField(TEXT("on_target"),OnTarget)
            || !C->GetKnownSpells().Contains(Spell) || !Dat->TryGetRetailSpellTargeting(Spell,Flags,Mask,Projectile)
            || OnTarget==((Flags&8u)!=0 || Mask==0) || !Requested || (!OnTarget && Requested!=C->GetPlayerGuid())
            || !ResolvePluginSpellTarget(Spell,Requested,Resolved) || (OnTarget && Resolved!=Requested))
        {Error=TEXT("Unknown spell or incompatible cast target");return false;}
        if(PendingSpell || ConfirmedBuffAckAt || InventoryInteractionPending() || P.CombatTransitionIntent ||
            !PhysicalAttackOwner.IsEmpty() || C->IsUseBusy() || Session->IsCursorBusy() || PC->IsPluginJumpPending() ||
            C->IsInPortalSpace() || PC->IsWorldTransitionActive() || Session->IsServerAttackInProgress() ||
            !Session->IsCombatModeConfirmed(8) || FPlatformTime::Seconds()<P.NextAction ||
            !C->GetEquippedItems().ContainsByPredicate([](const FACEWorldObject& Item){return (uint32(Item.ItemType)&0x8000u)!=0;}))
        {Error=TEXT("Spell casting is not ready");return false;}
        // Only forward the validated intent; arbitrary companion fields cannot change combat policy.
        auto Intent=MakeShared<FJsonObject>();
        Intent->SetStringField(TEXT("action"),TEXT("cast"));Intent->SetStringField(TEXT("activity"),TEXT("meta"));
        Intent->SetNumberField(TEXT("spell"),Spell);Intent->SetNumberField(TEXT("target"),uint32(Requested));
        Execute(P,Intent);
        if(PendingSpell==Spell && PendingSpellTarget==Resolved && PendingSpellOwner==P.Id)return true;
        Error=TEXT("Cast did not start");return false;
    }
    if(Kind==TEXT("chatbox_paste"))
    {
        FString Text;
        auto* PC=Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        auto* Binder=PC ? PC->GetActionDeckBinder() : nullptr;
        if(Binder && A->HasTypedField<EJson::String>(TEXT("text")) && A->TryGetStringField(TEXT("text"),Text) && Binder->PasteChatDraft(Text)) return true;
        Error=TEXT("A visible chat entry and a single-line draft are required");
        return false;
    }
    if(Kind==TEXT("confirm_enlightenment"))
    {
        double Type=0,Context=0;
        if(C->GetSession() && A->TryGetNumberField(TEXT("type"),Type) && A->TryGetNumberField(TEXT("context"),Context))
        {
            const auto* Dialog=C->GetSession()->GetConfirmations().FindByPredicate([&](const FACEConfirmation& D)
            {return D.Type==Type && D.Context==Context && D.Prompt==S(A,TEXT("prompt")) && IsEnlightenmentQuestion(D.Prompt);});
            if(Dialog && C->GetSession()->RespondToConfirmation(Dialog->Type,Dialog->Context,true))return true;
        }
        Error=TEXT("Enlightenment confirmation changed or unavailable");return false;
    }
    if (Kind == TEXT("spend_xp"))
    {
        const auto& Vitals = C->GetPlayerVitalsView();
        const FString Target = S(A, TEXT("target"));
        double Id = 0, Amount = 0, ExpectedSpent = 0;
        if (!Vitals.bValid || !A->TryGetNumberField(TEXT("id"), Id) ||
            !A->TryGetNumberField(TEXT("amount"), Amount) || !A->TryGetNumberField(TEXT("expected_spent"), ExpectedSpent) ||
            !(Id >= 1 && Id <= MAX_int32 && Amount >= 1 && Amount <= MAX_int32) ||
            Id != int32(Id) || Amount != int32(Amount) || Amount > Vitals.AvailableExperience)
        { Error = TEXT("Invalid XP request or insufficient available XP"); return false; }
        const int32 TargetId = int32(Id);
        if (Target == TEXT("attribute") && TargetId <= 6 && ExpectedSpent == Vitals.GetAttributeXpSpent(TargetId))
        { C->SendRaiseAttribute(TargetId, int32(Amount)); return true; }
        if (Target == TEXT("vital") && (TargetId == 1 || TargetId == 3 || TargetId == 5))
        {
            const auto Spent = TargetId == 1 ? Vitals.HealthXpSpent : TargetId == 3 ? Vitals.StaminaXpSpent : Vitals.ManaXpSpent;
            if (ExpectedSpent == Spent) { C->SendRaiseVital(TargetId, int32(Amount)); return true; }
        }
        if (Target == TEXT("skill"))
        {
            for (const auto& Skill : Vitals.Skills)
                if (Skill.SkillId == TargetId && (Skill.AdvancementClass == 2 || Skill.AdvancementClass == 3) && ExpectedSpent == Skill.XpSpent)
                { C->SendRaiseSkill(TargetId, int32(Amount)); return true; }
        }
        Error = TEXT("XP target is unavailable or its investment has changed");
        return false;
    }
    if (Kind == TEXT("fellowship"))
    {
        const double Target = N(A, TEXT("target"));
        if (!(Target >= 0 && Target <= MAX_uint32 && Target == uint32(Target)))
        { Error = TEXT("Invalid fellowship target"); return false; }
        Error = PerformFellowshipAction(S(A, TEXT("operation")), S(A, TEXT("name")), int32(uint32(Target)), C->IsCharacterOptionSet(0x0F));
        return Error.IsEmpty();
    }
    if (Kind == TEXT("allegiance"))
    {
        const int32 TargetId = Id(A, TEXT("target"));
        FACEWorldObject Target;
        if (!TargetId || TargetId == C->GetPlayerGuid() || !C->GetWorldObject(TargetId, Target) || !Target.bIsPlayer)
        { Error = TEXT("Choose another nearby player"); return false; }
        const FString Op = S(A, TEXT("operation"));
        if (Op == TEXT("swear")) C->SendSwearAllegiance(TargetId);
        else if (Op == TEXT("break")) C->SendBreakAllegiance(TargetId);
        else { Error = TEXT("Unknown allegiance operation"); return false; }
        return true;
    }
    if (Kind == TEXT("player_option"))
    {
        double Option;
        bool Enabled;
        if (!A->TryGetNumberField(TEXT("option"), Option) || !(Option >= 0 && Option <= MAX_int32) ||
            Option != int32(Option) || !ACECharacterOptions::Find(int32(Option)) || !A->HasTypedField<EJson::Boolean>(TEXT("enabled")) || !A->TryGetBoolField(TEXT("enabled"), Enabled))
        { Error = TEXT("Invalid character option or value"); return false; }
        C->SendSetSingleCharacterOption(int32(Option), Enabled);
        return true;
    }
    if (Kind == TEXT("follow_player"))
    {
        const double Id = N(A, TEXT("target"));
        if (Id >= 1 && Id <= MAX_uint32 && Id == uint32(Id) && SetUCMFollowTarget(true, int32(uint32(Id)))) return true;
        Error = TEXT("Could not set UCM follow target");
        return false;
    }
    if (Kind == TEXT("set_meta_state"))
    {
        const FString State = S(A, TEXT("meta_state")).TrimStartAndEnd();
        if (State.IsEmpty() || State.Contains(TEXT("\r")) || State.Contains(TEXT("\n")))
        { Error = TEXT("Expected a UCM meta state name"); return false; }
        if (RunUCMCommand(TEXT("setmetastate ") + State)) return true;
        Error = Notice;
        return false;
    }
    if (Kind == TEXT("combat_mode"))
    {
        const double Mode = N(A, TEXT("mode"));
        if (Mode != 1 && Mode != 2 && Mode != 4 && Mode != 8)
        { Error = TEXT("Invalid combat mode"); return false; }
        C->SendChangeCombatMode(int32(Mode));
        return true;
    }
    if (Kind == TEXT("apply_item"))
    {
        FACEWorldObject Item, Target;
        if (C->IsUseBusy() || C->GetSession()->IsCursorBusy()
            || !C->GetWorldObject(Id(A, TEXT("item")), Item) || !C->IsOwnedInventoryItem(Item)
            || C->GetTradeSelfItems().Contains(Item.Guid) || !C->GetWorldObject(Id(A, TEXT("target")), Target)
            || (ACEVTObjectClass::Classify(Item) == 20 && C->GetPlayerVitals().CombatMode != 8))
        { Error = TEXT("Item is unavailable for targeted use"); return false; }
        if (C->IsOwnedInventoryItem(Target)) C->SelectInventoryObject(Target.Guid);
        else if (Target.Guid == C->GetPlayerGuid() || (Target.IsSelectableWorldObject() && SameArea(C->GetPlayerPosition(), Target.Position)))
            C->SelectObject(Target.Guid);
        else { Error = TEXT("Item use target is no longer accessible"); return false; }
        C->SendUseWithTarget(Item.Guid, Target.Guid);
        return true;
    }
    if (Kind == TEXT("give_item") || Kind == TEXT("give_amount"))
    {
        FACEWorldObject Item, Target;
        auto* PC = Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        auto* Binder = PC ? PC->GetActionDeckBinder() : nullptr;
        if (!Binder || C->IsUseBusy() || C->GetSession()->IsCursorBusy()
            || !C->GetWorldObject(Id(A, TEXT("item")), Item) || !C->IsOwnedInventoryItem(Item)
            || C->GetTradeSelfItems().Contains(Item.Guid) || !C->GetWorldObject(Id(A, TEXT("target")), Target)
            || Target.Guid == C->GetPlayerGuid() || Target.bDying || !Target.IsGiveOrCreatureTarget()
            || !Target.IsSelectableWorldObject() || !SameArea(C->GetPlayerPosition(), Target.Position))
        { Error = TEXT("Item or give recipient is unavailable"); return false; }
        int32 Amount = Binder->GetSelectedItemAmount(Item.Guid);
        if (Kind == TEXT("give_amount"))
        {
            double Requested = 0;
            if (!A->TryGetNumberField(TEXT("amount"), Requested) || !FMath::IsFinite(Requested)
                || Requested < 1 || Requested > FMath::Max(1, int32(Item.StackSize)) || Requested != FMath::FloorToDouble(Requested))
            { Error = TEXT("Give amount is unavailable"); return false; }
            Amount = int32(Requested);
        }
        PC->BeginUseApproach(Target.Guid, Target.UseRadius > 0 ? Target.UseRadius : .6f, false, false);
        C->SendGiveObjectRequest(Target.Guid, Item.Guid, Amount);
        return true;
    }
    if (Kind == TEXT("close_container"))
    {
        const int32 Guid = Id(A, TEXT("container"));
        FACEWorldObject Root;
        if (!Guid || Guid != C->GetOpenExternalContainerGuid() || !C->GetWorldObject(Guid, Root)) return true;
        const FString Filter = S(A, TEXT("container_kind"));
        if ((Filter == TEXT("corpse") && Root.IsCorpse())
            || (Filter == TEXT("chest") && ACEVTObjectClass::Classify(Root) == 10 && !Root.IsCorpse()))
            C->SendNoLongerViewingContents(Guid);
        return true;
    }
    if (Kind == TEXT("use_item"))
    {
        const int32 Guid = Id(A, TEXT("item"));
        auto* PC = Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        auto* Binder = PC ? PC->GetActionDeckBinder() : nullptr;
        FACEWorldObject Item;
        if (!Binder || (!C->GetWorldObject(Guid, Item) && Guid != C->GetPlayerGuid()))
        { Error = TEXT("Use target is unavailable"); return false; }
        if (Guid == C->GetPlayerGuid() || C->IsOwnedInventoryItem(Item)) Binder->UseActionDeckItem(Guid);
        else if (Item.IsSelectableWorldObject() && SameArea(C->GetPlayerPosition(), Item.Position))
        {
            const double Hold = N(A, TEXT("portal_navigation_seconds"));
            const int32 Class = ACEVTObjectClass::Classify(Item);
            if (Hold > 0 && (Class == 14 || Class == 37))
            {
                P.PortalNavigationUntil = FPlatformTime::Seconds() + FMath::Min(Hold, 60.0);
                P.PortalNavigationSequence = C->GetTeleportSeq();
            }
            PC->InteractWithObject(Guid);
        }
        else { Error = TEXT("Use target is no longer accessible"); return false; }
        return true;
    }
    if(Kind==TEXT("profile_equip") || Kind==TEXT("profile_unequip"))
    {
        FACEWorldObject Item;
        const auto Session=C->GetSession();
        const int32 Guid=Id(A,TEXT("item"));
        const bool PutAway=Kind==TEXT("profile_unequip");
        if(!Session || P.VMSession.Pin()!=Session || !P.Companion || !P.Permissions.Contains(TEXT("commands")) ||
            !C->GetWorldObject(Guid,Item) || !IsOwnedPluginItem(Item) || Item.WeenieClassId!=Id(A,TEXT("wcid")) ||
            C->IsInPortalSpace() || C->IsUseBusy() || Session->IsCursorBusy() || Session->IsInventoryTransferPending() ||
            InventoryInteractionPending() || (C->GetTradeSelfItems().Contains(Guid) || C->GetTradeSelfItems().Contains(Item.ContainerId)) || FPlatformTime::Seconds()<P.NextAction)
        {Error=TEXT("Equipment transaction requires an idle character and the original owned item");return false;}
        if(PutAway)
        {
            const int32 Destination=C->FindPickupContainer(Guid,0);
            if(!Item.CurrentWieldedLocation || !Destination)
            {Error=TEXT("Equipped item changed or no pack has room");return false;}
            C->SendPutItemInContainer(Guid,Destination,0);
        }
        else
        {
            const int32 Class=ACEVTObjectClass::Classify(Item);
            const auto* Appraisal=GetEquipmentAppraisal(Item);
            if(Item.CurrentWieldedLocation || !Item.ValidLocations || !(Class==1||Class==2||Class==3||Class==4||Class==9||Class==11||Class==31) ||
                !Appraisal || !Appraisal->bSuccess || !ACEPluginEquipment::WieldFailure(*Appraisal,C->GetPlayerVitalsView()).IsEmpty())
            {Error=TEXT("Equipment item no longer meets the wield requirements");return false;}
            const int64 Slot=ACEEquipmentRules::ResolveWieldLocation(*C,Item,0);
            if(!Slot || (Slot&Item.ValidLocations)!=Slot){Error=TEXT("No available equipment slot");return false;}
            C->SendGetAndWieldItem(Guid,Slot);
        }
        P.NextAction=FPlatformTime::Seconds()+.5;
        return true;
    }

    if (Kind == TEXT("equip_wand"))
    {
        FACEWorldObject Item;
        constexpr int32 WandSlot=0x01000000;
        if(C->IsUseBusy() || C->GetSession()->IsCursorBusy() || C->GetPlayerVitalsView().CombatMode!=1 ||
            !C->GetWorldObject(Id(A,TEXT("item")),Item) || !C->IsOwnedInventoryItem(Item) ||
            !(Item.ItemType & ACEItemType::Caster) || !(Item.ValidLocations & WandSlot) ||
            C->GetTradeSelfItems().Contains(Item.Guid))
        {Error=TEXT("Wand unavailable for equipping");return false;}
        const auto* Appraisal=GetEquipmentAppraisal(Item);
        if(!Appraisal || !Appraisal->bSuccess || !ACEPluginEquipment::WieldFailure(*Appraisal,C->GetPlayerVitalsView()).IsEmpty())
        {Error=TEXT("Wand appraisal or wield requirements unavailable");return false;}
        C->SendGetAndWieldItem(Item.Guid,WandSlot);
        return true;
    }
    if (Kind == TEXT("drop_item"))
    {
        FACEWorldObject Item;
        if (C->IsUseBusy() || C->GetSession()->IsCursorBusy()
            || !C->GetWorldObject(Id(A, TEXT("item")), Item) || !C->IsOwnedInventoryItem(Item)
            || !Item.CanDropToWorld() || C->GetTradeSelfItems().Contains(Item.Guid))
        { Error = TEXT("Item is unavailable for dropping"); return false; }
        C->SendDropItem(Item.Guid);
        return true;
    }
    if(Kind==TEXT("trade_accept"))
    {
        const FString Mode=S(A,TEXT("mode"));
        if((Mode!=TEXT("profile") && Mode!=TEXT("partner")) ||
            !ACEPluginTradeAcceptance::CanAccept(*C,S(A,TEXT("offer_token")),N(A,TEXT("stamp")),Id(A,TEXT("target")),Mode==TEXT("partner")))
        {Error=TEXT("Trade session, offer contents or acceptance state changed");return false;}
        C->SendAcceptTrade();
        return true;
    }
    if(TradeAction)
    {
        const int32 Partner=Id(A,TEXT("target")),ItemId=Id(A,TEXT("item"));
        double Stamp=0,ExpectedCount=0,Amount=0;
        FACEWorldObject Item;
        const auto* Appraisal=Appraisals.Find(ItemId);
        if(!Partner || C->GetTradePartnerGuid()!=Partner || C->HasAcceptedTrade() ||
            !A->TryGetNumberField(TEXT("stamp"),Stamp) || Stamp==0 || Stamp!=C->GetSession()->GetTradeStamp() ||
            C->IsUseBusy() || C->GetSession()->IsCursorBusy() || !C->GetWorldObject(ItemId,Item) ||
            ACEInventoryRules::IsContainer(Item) || ACEVTObjectClass::Classify(Item)==38 || Item.Attuned>0 ||
            !ACEItemTools::Transferable(C,Item) || !Appraisal || !Appraisal->bSuccess ||
            Appraisal->IntProperties.FindRef(114)>0 || Appraisal->IntProperties.FindRef(171)>1 ||
            Appraisal->IntProperties.FindRef(179)>1 || !Appraisal->StringProperties.FindRef(7).IsEmpty() ||
            !A->TryGetNumberField(TEXT("expected_count"),ExpectedCount) || ExpectedCount!=FMath::Max(1,Item.StackSize) ||
            !A->TryGetNumberField(TEXT("amount"),Amount) || Amount<1 || Amount!=FMath::FloorToDouble(Amount))
        { Error=TEXT("Trade window or eligible item changed");return false; }
        if(Kind==TEXT("trade_offer"))
        {
            if(Amount!=ExpectedCount){Error=TEXT("Trade offer requires the complete stack");return false;}
            C->SendAddToTrade(ItemId,0);
            return true;
        }
        if(Amount>=ExpectedCount || Id(A,TEXT("container"))!=C->GetPlayerGuid())
        {Error=TEXT("Trade split requires a partial stack and the main pack");return false;}
    }
    if (MoveItem || Kind == TEXT("split_stack") || Kind==TEXT("trade_split"))
    {
        const int32 Item = Id(A, TEXT("item")), Destination = Id(A, TEXT("container"));
        const double Amount = N(A, TEXT("amount")), Slot = N(A, TEXT("slot"));
        FACEWorldObject Source, Pack;
        const auto* PC = Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController());
        auto* Binder = PC ? PC->GetActionDeckBinder() : nullptr;
        const int32 OpenContainer = C->GetOpenExternalContainerGuid();
        auto AccessibleItem = [&](const FACEWorldObject& Object)
        {
            if (C->IsOwnedInventoryItem(Object)) return true;
            int32 Child = Object.Guid, Parent = Object.ContainerId;
            TSet<int32> Seen;
            while (OpenContainer && Parent && !Seen.Contains(Parent))
            {
                Seen.Add(Parent);
                const auto* Contents = C->GetSession()->GetContainerContents(Parent);
                if (!Contents || !Contents->ContainsByPredicate([Child](const auto& Ref){ return Ref.ItemGuid == Child; }))
                    return false;
                if (Parent == OpenContainer) return true;
                FACEWorldObject Bag;
                if (!C->GetWorldObject(Parent, Bag)) return false;
                Child = Parent;
                Parent = Bag.ContainerId;
            }
            return false;
        };
        if (!Binder || C->IsUseBusy() || C->GetSession()->IsCursorBusy()
            || !C->GetWorldObject(Item, Source) || !AccessibleItem(Source)
            || C->GetTradeSelfItems().Contains(Item) || (!MoveItem && (Amount < 1 || Amount > Source.StackSize))
            || Slot < 0 || Slot > MAX_int32 || Slot != FMath::FloorToDouble(Slot) || Amount != FMath::FloorToDouble(Amount)
            || !Destination || Destination == Item
            || (Destination != C->GetPlayerGuid() && Destination != OpenContainer && (!C->GetWorldObject(Destination, Pack)
                || !AccessibleItem(Pack) || Pack.ItemsCapacity <= 0 || C->GetTradeSelfItems().Contains(Destination))))
        { Error = TEXT("Stack or destination unavailable for splitting"); return false; }
        bool Merge = false;
        A->TryGetBoolField(TEXT("merge"), Merge);
        if (!MoveItem) C->SelectInventoryObject(Item);
        Binder->MoveInventoryAmount(Item, Destination, int32(Slot), MoveItem ? FMath::Max(1, Source.StackSize) : int32(Amount), Merge);
        return true;
    }
    if(Kind==TEXT("identify"))
    {
        FACEWorldObject Item;const double Now=FPlatformTime::Seconds();
        if(Now<P.NextCommand){Error=TEXT("Identify rate limit (one per second)");return false;}
        // Worn gear counts as owned: GearCheck baselines appraise every equipped piece.
        if(!C->GetWorldObject(Id(A,TEXT("target")),Item)||(!C->IsOwnedInventoryItem(Item)
            && !(Item.WielderId && Item.WielderId==C->GetPlayerGuid())
            && !(Item.CurrentWieldedLocation && Item.ParentGuid==C->GetPlayerGuid())
            && !(Item.ContainerId && Item.ContainerId==C->GetOpenExternalContainerGuid())
            &&(!Item.IsSelectableWorldObject()||!SameArea(C->GetPlayerPosition(),Item.Position)
                ||FVector::DistSquared(C->GetPlayerPosition().ToUnrealLocation(),Item.Position.ToUnrealLocation())>FMath::Square(24000.))))
        {Error=TEXT("Identify target is no longer nearby or owned");return false;}
        P.NextCommand=Now+1;
        // Observers request one appraisal without taking UCM's action ownership
        // or changing the player's selection/examination panel.
        C->RequestBackgroundAppraisal(Item.Guid);return true;
    }
    if(Kind==TEXT("select")||Kind==TEXT("select_item")||Kind==TEXT("waypoint"))
    {
        FACEWorldObject O;
        const bool Selecting=Kind!=TEXT("waypoint");
        const bool Found=C->GetWorldObject(Id(A,TEXT("target")),O),Owned=Found&&P.Api>=2&&Selecting&&IsOwnedPluginItem(O);
        bool InContainer=false;
        if(Found && P.Api>=2 && Selecting)
        {
            const auto Session=C->GetSession();
            int32 Container=O.ContainerId;
            const int32 Requested=Id(A,TEXT("container"));
            if(A->HasField(TEXT("container")))
            {
                if(!Requested||!A->HasTypedField<EJson::Number>(TEXT("container")))
                {Error=TEXT("container must be a positive object ID");return false;}
                const auto* Contents=Session->GetContainerContents(Requested);
                // When present, the server's contents list is authoritative.
                const bool Member=Contents?Contents->ContainsByPredicate([&](const auto& Item){return Item.ItemGuid==O.Guid;}):Container==Requested;
                if(!Member){Error=TEXT("Item is no longer in the requested container");return false;}
                Container=Requested;
            }
            TSet<int32> Seen;int32 Child=O.Guid;
            for(int32 Depth=0;Container && Depth<32 && !Seen.Contains(Container);++Depth)
            {
                Seen.Add(Container);
                if(const auto* Contents=Session->GetContainerContents(Container))
                    if(!Contents->ContainsByPredicate([&](const auto& Item){return Item.ItemGuid==Child;}))
                    {Error=TEXT("Item is no longer in the container");return false;}
                if(Container==C->GetPlayerGuid() || Container==C->GetOpenExternalContainerGuid())
                {InContainer=true;break;}
                FACEWorldObject Parent;
                if(!C->GetWorldObject(Container,Parent))break;
                Child=Container;Container=Parent.ContainerId;
            }
        }
        if(Kind==TEXT("select_item")&&!InContainer)
        {Error=TEXT("Item must be in your inventory or a currently open container");return false;}
        const bool SelectingSelf = Kind == TEXT("select") && Found && O.Guid == C->GetPlayerGuid();
        if(!Found||(!SelectingSelf&&!Owned&&!InContainer&&(!O.IsSelectableWorldObject()||!SameArea(C->GetPlayerPosition(),O.Position)
            ||FVector::DistSquared(C->GetPlayerPosition().ToUnrealLocation(),O.Position.ToUnrealLocation())>FMath::Square(24000.))))
        {Error=TEXT("Target is no longer nearby");return false;}
        if(Selecting)
        {
            if(O.IsUiHidden()||O.IsUnnamedDecoration()){Error=TEXT("Item cannot be selected");return false;}
            if(Owned||InContainer)C->SelectInventoryObject(O.Guid);else C->SelectObject(O.Guid);
            return C->GetSelectedObject().Guid==O.Guid;
        }
        // The navigation HUD is a host service, including when the atlas is absent.
        const FVector2D Coordinates=ACEWaypoint::Coordinates(O.Position);const uint32 Dungeon=(uint32(O.Position.CellId)&65535)>=256?(uint32(O.Position.CellId)&0xFFFF0000):0;
        FVector2D Previous;uint32 PreviousDungeon=0;
        if(!IsWaypointEnabled()||!GetWaypoint(Previous,PreviousDungeon)||PreviousDungeon!=Dungeon||!Coordinates.Equals(Previous,.002))SetWaypoint(Coordinates,Dungeon,true);
        return true;
    }
    if(FPlatformTime::Seconds()<P.NextCommand){Error=TEXT("Command rate limit (one per second)");return false;}
    const FString Text=ACEClientChatCommands::CanonicalLine(S(A,TEXT("text")).TrimStartAndEnd());FString Command,Arguments;
    Text.Split(TEXT(" "),&Command,&Arguments);if(Command.IsEmpty())Command=Text;Command=Command.ToLower();Arguments=Arguments.TrimStartAndEnd();
    if(Text.Len()>512||Text.Contains(TEXT("\n"))||Text.Contains(TEXT("\r"))){Error=TEXT("Invalid command");return false;}
    P.NextCommand=FPlatformTime::Seconds()+1;
    bool Ok=false;
    if(Command==TEXT("/acueucm")){auto Peer=Find(TEXT("ucm"));if(Peer&&Peer->Enabled)Ok=RunUCMCommand(Arguments);}
    else if(Command==TEXT("/acueitems")){auto Peer=Find(TEXT("itemtools"));if(Peer&&Peer->Enabled)Ok=RunItemToolsCommand(Arguments);}
    else if(Command==TEXT("/myquests")&&Arguments.IsEmpty()){C->SendChatMessage(TEXT("/myquests"));return true;}
    else {Error=TEXT("Supported commands: /acueucm, /acueitems, /myquests");return false;}
    if(!Ok)Error=Notice.IsEmpty()?TEXT("Command target must be enabled and configured"):Notice;return Ok;
}

bool UACEPluginSubsystem::ApplyCompanionOutput(FACEClientPlugin& P,const TSharedPtr<FJsonObject>& O,FString& Error)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    // Validate the complete presentation before replacing the current one.
    const TSharedPtr<FJsonObject>* Presentation=nullptr;
    if(O->HasField(TEXT("presentation")))
    {
        if(!P.Permissions.Contains(TEXT("ui"))||!O->TryGetObjectField(TEXT("presentation"),Presentation))
        {Error=TEXT("presentation requires ui permission and an object");return false;}
        if(!ACEPluginPresentation::Valid(*Presentation,Error))return false;
    }
    const TSharedPtr<FJsonObject>* State=nullptr;const TArray<TSharedPtr<FJsonValue>> *Rows=nullptr,*Markers=nullptr,*Messages=nullptr;
    if(O->HasField(TEXT("state"))&&(!P.Permissions.Contains(TEXT("state"))||!O->TryGetObjectField(TEXT("state"),State)||FTCHARToUTF8(*Encode(*State)).Length()>65536))
    {Error=TEXT("State requires state permission and an object of at most 64 KiB");return false;}
    if(O->HasField(TEXT("ui")))
    {
        if(!P.Permissions.Contains(TEXT("ui"))||!List(O,TEXT("ui"),128,Rows)){Error=TEXT("UI requires ui permission and at most 128 rows");return false;}
        if(!ValidatePluginUI(*Rows,Error))return false;
    }
    // Extra desktop windows: [{id, title, ui}], rendered like ui and opened with the window service's view.
    TArray<FACEClientPlugin::FView> ParsedViews;bool HasViews=false;
    if(O->HasField(TEXT("windows")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Views=nullptr;
        if(!P.Permissions.Contains(TEXT("ui"))||!List(O,TEXT("windows"),4,Views)){Error=TEXT("windows requires ui permission and at most 4 windows");return false;}
        HasViews=true;
        for(const auto& V:*Views)
        {
            const TSharedPtr<FJsonObject>* W=nullptr;const TArray<TSharedPtr<FJsonValue>>* ViewRows=nullptr;FACEClientPlugin::FView View;
            const auto ValidId=[](const FString& Id){if(Id.IsEmpty()||Id.Len()>32)return false;for(const TCHAR C:Id)if(!((C>='a'&&C<='z')||(C>='0'&&C<='9')||C=='_'))return false;return true;};
            if(!V->TryGetObject(W)||!(*W)->TryGetStringField(TEXT("id"),View.Id)||!ValidId(View.Id)
                ||ParsedViews.ContainsByPredicate([&View](const auto& Other){return Other.Id==View.Id;})
                ||((*W)->HasField(TEXT("title"))&&(!(*W)->TryGetStringField(TEXT("title"),View.Title)||View.Title.Len()>64||View.Title.Contains(TEXT("\n"))||View.Title.Contains(TEXT("\r"))))
                ||!List(*W,TEXT("ui"),128,ViewRows))
            {Error=TEXT("Each window needs a unique id (1-32 of a-z, 0-9, _), an optional one-line title of up to 64 characters and ui with at most 128 rows");return false;}
            if(!ValidatePluginUI(*ViewRows,Error))return false;
            View.Rows=*ViewRows;ParsedViews.Add(MoveTemp(View));
        }
    }
    const TArray<TSharedPtr<FJsonValue>>* Aliases=nullptr;
    TArray<FACEPluginChatAlias> ParsedAliases;
    if(O->HasField(TEXT("chat_aliases")))
    {
        if(!ACEPluginChatAliases::Allowed(P) || !List(O,TEXT("chat_aliases"),32,Aliases))
        {Error=TEXT("chat_aliases requires companion chat_filter and commands permissions and up to 32 rules");return false;}
        if(!ACEPluginChatAliases::Parse(*Aliases,ParsedAliases,Error))return false;
    }
    const TArray<TSharedPtr<FJsonValue>>* ChatFilters=nullptr;
    TArray<FACEPluginChatFilter> ParsedFilters;
    const TArray<TSharedPtr<FJsonValue>>* Subscriptions=nullptr;TArray<FACEPluginChatFilter> ParsedSubscriptions;
    if(O->HasField(TEXT("chat_subscriptions")))
    {
        if(!P.Permissions.Contains(TEXT("chat"))||!List(O,TEXT("chat_subscriptions"),32,Subscriptions))
        {Error=TEXT("chat_subscriptions requires chat permission and at most 32 rules");return false;}
        if(!ValidatePluginChatFilters(*Subscriptions,ParsedSubscriptions,Error))return false;
    }
    if(O->HasField(TEXT("chat_filters")))
    {
        if(!P.Permissions.Contains(TEXT("chat_filter"))||!List(O,TEXT("chat_filters"),32,ChatFilters))
        {Error=TEXT("chat_filters requires chat_filter permission and at most 32 rules");return false;}
        if(!ValidatePluginChatFilters(*ChatFilters,ParsedFilters,Error))return false;
    }
    FACEPluginRouteStyle RouteStyle;
    const bool HasRouteStyle=O->HasField(TEXT("route_style"));
    if(HasRouteStyle)
    {
        const TSharedPtr<FJsonObject>* Style=nullptr;
        if(!P.Companion || !P.Permissions.Contains(TEXT("markers")) || !O->TryGetObjectField(TEXT("route_style"),Style)
            || !(*Style)->HasTypedField<EJson::Boolean>(TEXT("active")) || !(*Style)->TryGetBoolField(TEXT("active"),RouteStyle.Active))
        {Error=TEXT("Route style requires companion markers permission and a boolean active flag");return false;}
        if(RouteStyle.Active)
        {
            auto ReadColor=[&](const TCHAR* Key,uint32& Value)
            {
                double Number;
                if(!(*Style)->HasTypedField<EJson::Number>(Key) || !(*Style)->TryGetNumberField(Key,Number) || !FMath::IsFinite(Number)
                    || Number<MIN_int32 || Number>MAX_uint32 || Number!=double(int64(Number)))return false;
                Value=uint32(int64(Number));return true;
            };
            auto ReadFlag=[&](const TCHAR* Key,bool& Value)
            {return (*Style)->HasTypedField<EJson::Boolean>(Key) && (*Style)->TryGetBoolField(Key,Value);};
            if(!ReadColor(TEXT("line_color"),RouteStyle.LineColor) || !ReadColor(TEXT("current_color"),RouteStyle.CurrentColor)
                || !ReadFlag(TEXT("lines"),RouteStyle.Lines) || !ReadFlag(TEXT("current"),RouteStyle.Current)
                || !ReadFlag(TEXT("scale_current"),RouteStyle.ScaleCurrent)
                || !(*Style)->HasTypedField<EJson::Number>(TEXT("offset_m")) || !(*Style)->TryGetNumberField(TEXT("offset_m"),RouteStyle.OffsetMeters)
                || !FMath::IsFinite(RouteStyle.OffsetMeters) || FMath::Abs(RouteStyle.OffsetMeters)>100)
            {Error=TEXT("Invalid route style flags, ARGB colors or ground offset");return false;}
        }
    }
    FACEPluginTerrain ParsedTerrain;
    if(O->HasField(TEXT("terrain_overlay")))
    {
        const TSharedPtr<FJsonObject>* Terrain=nullptr;
        if(!P.Permissions.Contains(TEXT("terrain")) || !O->TryGetObjectField(TEXT("terrain_overlay"),Terrain))
        {Error=TEXT("terrain_overlay requires terrain permission and an object");return false;}
        if(!ACEPluginTerrain::Parse(*Terrain,ParsedTerrain,Error))return false;
    }
    TArray<FACEPluginMarker> Parsed;
    const TArray<TSharedPtr<FJsonValue>>* Plates=nullptr;
    TArray<FACEPluginWorldPlate> ParsedPlates;
    if(O->HasField(TEXT("world_plates")))
    {
        if(!P.Permissions.Contains(TEXT("ui"))||!P.Permissions.Contains(TEXT("markers"))||!List(O,TEXT("world_plates"),ACEPluginWorldPlate::MaxPerPlugin,Plates))
        {Error=TEXT("Invalid world_plates list or missing ui and markers permissions");return false;}
        if(!ACEPluginWorldPlate::Parse(*Plates,ParsedPlates,Error,FPlatformTime::Seconds()))return false;
    }
    if(O->HasField(TEXT("markers")))
    {
        if(!P.Permissions.Contains(TEXT("markers"))||!List(O,TEXT("markers"),32,Markers)){Error=TEXT("Markers require markers permission and at most 32 entries");return false;}
        for(const auto& V:*Markers)
        {
            if(V->Type!=EJson::Object){Error=TEXT("Invalid marker");return false;}const auto M=V->AsObject();FACEPluginMarker Result;Result.Id=Id(M,TEXT("id"));Result.Shape=S(M,TEXT("shape"));
            if(!Result.Id||!TArray<FString>{TEXT("arrow"),TEXT("!"),TEXT("diamond")}.Contains(Result.Shape)||!Color(S(M,TEXT("color")),Result.Color)){Error=TEXT("Invalid marker ID, shape or color");return false;}
            M->TryGetBoolField(TEXT("world"),Result.World);M->TryGetBoolField(TEXT("map"),Result.Map);Parsed.Add(Result);
        }
    }
    if(O->HasField(TEXT("messages")))
    {
        if(!P.Permissions.Contains(TEXT("messaging"))||!List(O,TEXT("messages"),8,Messages)){Error=TEXT("Messaging requires permission and at most eight messages per tick");return false;}
        for(const auto& V:*Messages)if(V->Type!=EJson::Object||S(V->AsObject(),TEXT("to")).Len()>64||S(V->AsObject(),TEXT("topic")).Len()>64||S(V->AsObject(),TEXT("text")).Len()>1024)
        {Error=TEXT("Invalid plugin message");return false;}
    }
    if (O->HasField(TEXT("hud_text")))
    {
        FString Text;
        if (!P.Permissions.Contains(TEXT("ui")) || !O->TryGetStringField(TEXT("hud_text"), Text) || Text.Len() > 256 || Text.Contains(TEXT("\n")) || Text.Contains(TEXT("\r")))
        {
            Error = TEXT("HUD text requires UI permission and a single line of up to 256 characters");
            return false;
        }
        P.HudText = MoveTemp(Text);
    }
    if(O->HasField(TEXT("suspend_world_rendering")))
    {
        uint8 Mode=0;bool Flag=false;FString Text;
        if(O->HasTypedField<EJson::Boolean>(TEXT("suspend_world_rendering"))&&O->TryGetBoolField(TEXT("suspend_world_rendering"),Flag))Mode=Flag?1:0;
        else if(O->HasTypedField<EJson::String>(TEXT("suspend_world_rendering"))&&O->TryGetStringField(TEXT("suspend_world_rendering"),Text)&&Text==TEXT("unfocused"))Mode=2;
        else {Error=TEXT("suspend_world_rendering must be true, false or \"unfocused\"");return false;}
        if(!P.Permissions.Contains(TEXT("ui"))){Error=TEXT("suspend_world_rendering requires ui permission");return false;}
        P.SuspendWorldRendering=Mode;
    }
    const bool GlobalsProvider=P.Provides.Contains(TEXT("global_variables"));
    if(O->HasField(TEXT("global_variables")))
    {
        const TSharedPtr<FJsonObject>* Globals=nullptr;const TSharedPtr<FJsonObject>* Values=nullptr;double Revision=0;
        // Lua cannot tell an empty table from an empty list.
        const TSharedPtr<FJsonObject> NoValues=MakeShared<FJsonObject>();const TArray<TSharedPtr<FJsonValue>>* EmptyList=nullptr;
        if(GlobalsProvider&&O->TryGetObjectField(TEXT("global_variables"),Globals)&&(*Globals)->TryGetArrayField(TEXT("values"),EmptyList)&&EmptyList->IsEmpty())Values=&NoValues;
        if(!GlobalsProvider||!O->TryGetObjectField(TEXT("global_variables"),Globals)||(!Values&&!(*Globals)->TryGetObjectField(TEXT("values"),Values))
            ||!(*Globals)->TryGetNumberField(TEXT("revision"),Revision)||!FMath::IsFinite(Revision)||Revision<0||FTCHARToUTF8(*Encode(*Values)).Length()>65536)
        {Error=TEXT("global_variables requires the global_variables role and {values={...}, revision=n} under 64 KiB");return false;}
        if(Revision>=P.PendingGlobalsRevision){P.PublishedGlobals=*Values;P.PublishedGlobalsRevision=Revision;}
    }
    if(O->HasField(TEXT("ucm_options")))
    {
        const TSharedPtr<FJsonObject>* Options=nullptr;bool Expression=false,Gear=false;
        if(!GlobalsProvider||!O->TryGetObjectField(TEXT("ucm_options"),Options)){Error=TEXT("ucm_options requires the global_variables role and an object");return false;}
        for(const auto& Pair:(*Options)->Values)
            if((Pair.Key!=TEXT("expression_engine")&&Pair.Key!=TEXT("gear_observer"))||!Pair.Value||Pair.Value->Type!=EJson::Boolean)
            {Error=TEXT("ucm_options accepts boolean expression_engine and gear_observer");return false;}
        (*Options)->TryGetBoolField(TEXT("expression_engine"),Expression);(*Options)->TryGetBoolField(TEXT("gear_observer"),Gear);
        if(Gear&&!P.Permissions.Contains(TEXT("inventory"))){Error=TEXT("ucm_options.gear_observer requires inventory permission");return false;}
        P.UCMExpressionEngine=Expression;P.UCMGearObserver=Gear;
    }
    if(HasRouteStyle && !(P.RouteStyle==RouteStyle)){P.RouteStyle=RouteStyle;RouteRebuiltAt=0;}
    if(O->HasField(TEXT("terrain_overlay")))P.Terrain=ParsedTerrain;
    if(Presentation)P.Presentation=*Presentation;
    if(Aliases)P.ChatAliases=MoveTemp(ParsedAliases);
    if(ChatFilters)P.ChatFilters=MoveTemp(ParsedFilters);
    if(Subscriptions)
    {
        const bool Same=P.SelectiveChat&&P.ChatSubscriptions.Num()==ParsedSubscriptions.Num()&&[&]()
        {
            for(int32 I=0;I<ParsedSubscriptions.Num();++I)
            {
                const auto& A=P.ChatSubscriptions[I];const auto& B=ParsedSubscriptions[I];
                if(A.Id!=B.Id||A.Contains!=B.Contains||A.Prefix!=B.Prefix||A.Exact!=B.Exact||A.Pattern!=B.Pattern
                    ||A.Sender!=B.Sender||A.HasSender!=B.HasSender||A.SenderType!=B.SenderType||A.ChatType!=B.ChatType||A.CaseSensitive!=B.CaseSensitive)return false;
            }
            return true;
        }();
        P.ChatSubscriptions=MoveTemp(ParsedSubscriptions);P.SelectiveChat=true;
        if(!Same){P.ChatInbox.Empty();P.ChatInboxBytes=0;P.ChatInboxDropped=0;P.ChatCursor=PluginChatSerial;}
    }
    if(State&&(!P.SavedState||!FJsonValue::CompareEqual(FJsonValueObject(P.SavedState),FJsonValueObject(*State)))){P.SavedState=*State;P.StateDirty=true;}
    if(HasViews)
    {
        for(auto& View:ParsedViews)
        {
            const auto* Old=P.FindView(View.Id);
            const bool Same=Old&&Old->Title==View.Title&&FJsonValue::CompareEqual(FJsonValueArray(Old->Rows),FJsonValueArray(View.Rows));
            View.Revision=Same?Old->Revision:++P.ViewSerial;
        }
        P.Views=MoveTemp(ParsedViews);
    }
    if(Rows&&!FJsonValue::CompareEqual(FJsonValueArray(P.PanelRows),FJsonValueArray(*Rows))){P.PanelRows=*Rows;++P.PanelRevision;}
    if(Markers)P.Markers=MoveTemp(Parsed);
    if(Plates){P.WorldPlates=MoveTemp(ParsedPlates);++P.WorldPlateRevision;}
    if(Messages)for(const auto& V:*Messages)
    {
        const auto M=V->AsObject();auto Peer=Find(S(M,TEXT("to")));
        if(!Peer||!Peer->HasPresentation()||!Peer->Running||!Peer->Permissions.Contains(TEXT("messaging"))){P.CompanionError=TEXT("Message recipient is unavailable or lacks messaging permission");continue;}
        auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("type"),TEXT("message"));E->SetStringField(TEXT("sender"),P.Id);E->SetStringField(TEXT("topic"),S(M,TEXT("topic")));E->SetStringField(TEXT("text"),S(M,TEXT("text")));Event(Peer->PluginEvents,E,++PluginEventSerial);
    }
    if(O->HasField(TEXT("status")))P.Status=S(O,TEXT("status"));
    if(P.Companion&&S(O,TEXT("action"))==TEXT("stop")){StopCompanion(P,P.Status);return true;}
    const FString Action = S(O, TEXT("action"));
    FString ActionError;
    if ((P.Companion || Action == TEXT("command") || Action == TEXT("waypoint") || Action == TEXT("select_item")) &&
        !CompanionAction(P, O, ActionError))
    {
        P.CompanionError = ActionError;
        if (Action == TEXT("fellowship") || Action == TEXT("allegiance"))
        {
            auto Event = MakeShared<FJsonObject>();
            Event->SetStringField(TEXT("type"), Action + TEXT("_error"));
            Event->SetStringField(TEXT("operation"), S(O, TEXT("operation")).Left(32));
            Event->SetStringField(TEXT("error"), ActionError);
            QueuePluginEvent(P, Event);
        }
    }
    return true;
}

bool UACEPluginSubsystem::RunPluginCommand(const FString& Arguments)
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    // Callers print Notice after every command, so a success must not reprint the last failure.
    Notice.Empty();
    const FString Input = Arguments.TrimStartAndEnd();
    int32 End = 0;
    while (End < Input.Len() && !FChar::IsWhitespace(Input[End])) ++End;
    const FString Id = Input.Left(End);
    const FString Text = Input.Mid(End).TrimStart();
    auto P=Find(Id);
    if(!P||!P->HasPresentation()){Notice=TEXT("/acueplugin <companion-id> start | stop | <command text>");return false;}
    if (P->Companion && Text.Equals(TEXT("reload"), ESearchCase::IgnoreCase))
    {
        if (!StartCompanion(*P, true)) return false;
        Notice = TEXT("Reloaded ") + P->Name;
        return true;
    }
    if(Text.Equals(TEXT("start"),ESearchCase::IgnoreCase))
    {
        if(!Start(P->Id))return false;
        Notice=TEXT("Started ")+P->Name;return true;
    }
    if(Text.Equals(TEXT("stop"),ESearchCase::IgnoreCase)){Stop(P->Id,TEXT("Stopped"));Notice=TEXT("Stopped ")+P->Name;return true;}
    if(!P->Enabled||!P->Running||Text.Len()>512){Notice=TEXT("Start the enabled companion before sending commands (512 characters maximum).");return false;}
    auto E=MakeShared<FJsonObject>();E->SetStringField(TEXT("type"),TEXT("command"));E->SetStringField(TEXT("text"),Text);Event(P->PluginEvents,E,++PluginEventSerial);P->NextDecision=0;Notice=TEXT("Command sent to ")+P->Name;return true;
}

void UACEPluginSubsystem::TickCompanions()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(ACEPluginObservers);
    FCompanionReadBatch LocalBatch;
    TGuardValue<FCompanionReadBatch*> ReadGuard(CompanionReadBatch,CompanionReadBatch?CompanionReadBatch:&LocalBatch);
    auto& Batch=*CompanionReadBatch;
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    UpdateCompanionChatContext();
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    const bool InWorld=C->GetSessionState()==EACESessionState::InWorld;
    const bool Changed=CompanionSession.Pin()!=C->GetSession()||CompanionPlayer!=C->GetPlayerGuid()||CompanionServer!=C->GetServerName();
    for(const auto& P:Plugins)if(P->Companion)
    {
        if(Changed||!InWorld)
        {
            if(P->Running)StopCompanion(*P,TEXT("Waiting for character"));
            if(Changed)P->CompanionStopped=false;
        }
        if(InWorld&&P->Enabled&&!P->Running&&!P->CompanionStopped)StartCompanion(*P);
    }
    // One observer callback per frame, round-robin. Starting several companions
    // together must not concentrate their JSON/Lua/GC work into a half-second hitch.
    const int32 Count=Plugins.Num(),Start=Count?NextCompanionIndex%Count:0;
    for(int32 Offset=0;Offset<Count;++Offset)
    {
        const int32 Index=(Start+Offset)%Count;const auto P=Plugins[Index];
        if(!P->Companion||!P->Running)continue;
        const double Now=FPlatformTime::Seconds();if(Now<P->NextDecision)continue;
        NextCompanionIndex=(Index+1)%Count;P->NextDecision=Now+P->UpdateInterval;
        TSharedPtr<FJsonObject> Output;FString Error;
        // Turning a few hundred appraised items into Lua tables can cost 6-11 ms a
        // step (measured by ACE.Plugins.UtilityBeltStepCost). Plugins that declare
        // "reuse_inputs" only read their inputs, so they get the cached tables while
        // the client's cached inventory is unchanged. Others keep private copies.
        const bool ReuseInputs=P->ReuseInputs;
        const double StepStart=FPlatformTime::Seconds();
        // Read-only-input plugins get rarely read large fields on demand instead of every step.
        const bool LazyFields=ReuseInputs&&P->Api>=2;
        TSharedPtr<FJsonObject> StepSnapshot;
        {
            TGuardValue<bool> LazyGuard(bLazyPublicSnapshot,LazyFields);
            StepSnapshot=P->Api>=2?PublicSnapshot(*P):CompanionSnapshot(*P);
        }
        if(LazyFields)
        {
            TWeakObjectPtr<UACEPluginSubsystem> Self(this);const TWeakPtr<FACEClientPlugin> Plugin(P);
            P->VM->SetLazyFields(LazySnapshotFields(),[Self,Plugin](const FString& Field)->TSharedPtr<FJsonValue>
            {
                const auto Pinned=Plugin.Pin();
                return Self.IsValid()&&Pinned?Self->BuildLazySnapshotField(*Pinned,Field):nullptr;
            });
        }
        bool Ok=P->VM->Step(StepSnapshot,P->Profile,Output,Error,ReuseInputs);
        // Commands and services can change selection, inventory, policy or
        // session context synchronously, including nested snapshot consumers.
        const bool Mutates=Output && (Output->HasField(TEXT("action")) || Output->HasField(TEXT("requests")) || Output->HasField(TEXT("profile_patch")));
        if(Mutates)Batch.Reset();
        if(Ok&&Output)Ok=P->Api>=2?ApplyPublicOutput(*P,Output,Error):ApplyCompanionOutput(*P,Output,Error);
        if(Mutates)Batch.Reset();
        if(!Ok)StopCompanion(*P,TEXT("Script error: ")+Error);
        if(Now>=P->NextStateSave){FlushPluginState(*P);P->NextStateSave=Now+5;}
        LastCompanionStepId=P->Id;LastCompanionStepMs=(FPlatformTime::Seconds()-StepStart)*1000.;LastCompanionStepFrame=GFrameCounter;
        break;
    }
    CompanionSession=C->GetSession();CompanionPlayer=InWorld?C->GetPlayerGuid():0;CompanionServer=C->GetServerName();
    DrawPluginMarkers();
    UpdatePluginWorldPlates();
    UpdatePluginTerrain();
}

FString UACEPluginSubsystem::DescribeRecentCompanionStep() const
{
    if(LastCompanionStepFrame==MAX_uint64||GFrameCounter-LastCompanionStepFrame>1)return {};
    return FString::Printf(TEXT(" companionStep=%s %.1f ms"),*LastCompanionStepId,LastCompanionStepMs);
}

TArray<FACEPluginMarker> UACEPluginSubsystem::GetPluginMarkers() const
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    TArray<FACEPluginMarker> Result;auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    if(C->GetSessionState()!=EACESessionState::InWorld)return Result;
    for(const auto& P:Plugins)if(P->HasPresentation()&&P->Running&&P->Enabled&&P->Player==C->GetPlayerGuid())for(const auto& M:P->Markers)
    {FACEWorldObject O;if(C->GetWorldObject(M.Id,O)&&O.IsSelectableWorldObject()&&!O.bDying&&SameArea(C->GetPlayerPosition(),O.Position)&&FVector::DistSquared(C->GetPlayerPosition().ToUnrealLocation(),O.Position.ToUnrealLocation())<=FMath::Square(24000.)){Result.Add(M);if(Result.Num()>=128)return Result;}}
#if PLATFORM_WINDOWS
    TArray<FACEPluginMarker> DecalMarkers;
    AppendDecalMarkers(DecalMarkers,*C);
    for(const auto& M:DecalMarkers)
    {
        if(Result.Num()>=128)break;
        if(M.AtCoordinates)
        {
            if(FVector::DistSquared(C->GetPlayerPosition().ToUnrealLocation(),M.WorldPosition)<=FMath::Square(24000.))Result.Add(M);
            continue;
        }
        const auto* O=C->FindWorldObject(M.Id);
        if(!O||!O->IsSelectableWorldObject()||O->bDying||!SameArea(C->GetPlayerPosition(),O->Position)||
            FVector::DistSquared(C->GetPlayerPosition().ToUnrealLocation(),O->Position.ToUnrealLocation())>FMath::Square(24000.))continue;
        auto& Visible=Result.Add_GetRef(M);
        if(M.Shape==TEXT("Text")||M.Shape==TEXT("Cube")||M.Shape==TEXT("Ring"))
        {
            Visible.AtCoordinates=true;
            Visible.WorldPosition=O->Position.ToUnrealLocation()+M.AnchorOffset;
        }
    }
#endif
    return Result;
}

void UACEPluginSubsystem::DrawPluginMarkers()
{
    using namespace ACEPluginCompanionPrivate; using ACEPluginCompanionPrivate::S; using ACEPluginCompanionPrivate::N;
    const double Now=FPlatformTime::Seconds();if(Now<NextPluginMarkerDraw)return;NextPluginMarkerDraw=Now+.1;
    const auto Markers=GetPluginMarkers();auto* W=GetWorld();
    TSet<FString> LabelKeys;
    for(const auto& Marker:Markers)if(Marker.AtCoordinates&&Marker.Shape==TEXT("Text"))LabelKeys.Add(Marker.InstanceKey);
    for(auto It=CoordinateLabels.CreateIterator();It;++It)
        if(!LabelKeys.Contains(It.Key())||!It.Value().IsValid()||It.Value()->GetWorld()!=W)
        {if(It.Value().IsValid())It.Value()->DestroyComponent();It.RemoveCurrent();}
    if(!W||Markers.IsEmpty()){if(PluginMarkerMesh&&PluginMarkerMesh->GetNumSections())PluginMarkerMesh->ClearAllMeshSections();return;}
    if(!PluginMarkerMesh||PluginMarkerMesh->GetWorld()!=W)
    {
        if(PluginMarkerActor)PluginMarkerActor->Destroy();PluginMarkerActor=W->SpawnActor<AActor>();if(!PluginMarkerActor)return;
        PluginMarkerMesh=NewObject<UProceduralMeshComponent>(PluginMarkerActor);PluginMarkerActor->SetRootComponent(PluginMarkerMesh);
        PluginMarkerMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);PluginMarkerMesh->SetCastShadow(false);PluginMarkerMesh->SetCanEverAffectNavigation(false);
        PluginMarkerMesh->SetMaterial(0,GetGameInstance()->GetSubsystem<UACEDatSubsystem>()->GetVertexColorMaterial());PluginMarkerMesh->RegisterComponentWithWorld(W);
    }
    auto* C=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();const FVector Origin=C->GetPlayerPosition().ToUnrealLocation();
    const auto* PC=GetGameInstance()->GetFirstLocalPlayerController();const FVector Right=PC?PC->GetControlRotation().RotateVector(FVector::RightVector):FVector::RightVector;
    const auto* Presenter=W->GetAuthGameMode()?W->GetAuthGameMode()->FindComponentByClass<UACEWorldPresenterComponent>():nullptr;
    TArray<FVector> Vertices,Normals;TArray<FLinearColor> Colors;TArray<int32> Indices;
    for(const auto& M:Markers)if(M.World&&M.Icon.IsEmpty())
    {
        FVector Center=M.WorldPosition-Origin;
        if(M.AtCoordinates)
        {
            if(M.Shape==TEXT("Text"))
            {
                auto& Weak=CoordinateLabels.FindOrAdd(M.InstanceKey);
                if(!Weak.IsValid())
                {
                    auto* Label=NewObject<UTextRenderComponent>(PluginMarkerActor);
                    PluginMarkerActor->AddInstanceComponent(Label);
                    Label->SetHorizontalAlignment(EHTA_Center);Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
                    Label->SetCastShadow(false);Label->RegisterComponentWithWorld(W);Weak=Label;
                }
                auto* Label=Weak.Get();
                if(Label->Text.ToString()!=M.Label)Label->SetText(FText::FromString(M.Label));
                const float Size=float(M.IconScale.Z*100.);const FColor Ink=M.Color.ToFColorSRGB();
                if(Label->WorldSize!=Size)Label->SetWorldSize(Size);
                if(Label->TextRenderColor!=Ink)Label->SetTextRenderColor(Ink);
                auto Facing=M.Orientation;
                if(M.FaceCamera&&PC&&PC->PlayerCameraManager)
                {
                    Facing=(PC->PlayerCameraManager->GetCameraLocation()-M.WorldPosition).Rotation();
                    if(!M.TiltToCamera)Facing.Pitch=0;
                }
                Label->SetWorldLocationAndRotation(M.WorldPosition,Facing);
                continue;
            }
            if(M.Shape==TEXT("Cube")||M.Shape==TEXT("Ring"))
            {
                // Local forward is the SDK's Y scale (route length).
                const int32 Base=Vertices.Num();
                auto Vertex=[&](double Forward,double Side,double Up){
                    Vertices.Add(Center+M.Orientation.RotateVector(FVector(Forward*M.IconScale.Y,Side*M.IconScale.X,Up*M.IconScale.Z)*50.));
                    Normals.Add(FVector::UpVector);Colors.Add(M.Color);};
                auto Quad=[&](int32 A,int32 B,int32 D,int32 E){Indices.Append({Base+A,Base+B,Base+D,Base+A,Base+D,Base+E,Base+D,Base+B,Base+A,Base+E,Base+D,Base+A});};
                if(M.Shape==TEXT("Cube"))
                {
                    for(int32 I=0;I<8;++I)Vertex(I&1?1:-1,I&2?1:-1,I&4?1:-1);
                    Quad(0,1,3,2);Quad(4,5,7,6);Quad(0,2,6,4);Quad(1,3,7,5);Quad(0,1,5,4);Quad(2,3,7,6);
                }
                else for(int32 I=0;I<32;++I)
                {
                    const double Angle=2.*PI*I/32.;const double X=FMath::Cos(Angle),Y=FMath::Sin(Angle);
                    Vertex(X,Y,0);Vertex(.8*X,.8*Y,0);const int32 J=(I+1)%32;Quad(2*I,2*J,2*J+1,2*I+1);
                }
                continue;
            }
        }
        else
        {
            FACEWorldObject O;if(!C->GetWorldObject(M.Id,O))continue;
            Center=O.Position.ToUnrealLocation()-Origin+FVector(0,0,220);
            if(auto* Actor=Presenter?Presenter->FindEntityActor(M.Id):nullptr)Center=Actor->GetActorLocation()+FVector(0,0,FMath::Max(30.f,Actor->GetMeleeBodyHeight())+35)-Origin;
        }
        const float MarkerScale=M.Scale*(M.AutoScale?FMath::Clamp(float(Center.Size()/1000.),1.f,4.f):1.f);
        if(M.BouncePeriod>0)Center.Z+=M.BounceHeight*50.f*(1.-FMath::Cos(Now*2.*PI/M.BouncePeriod));
        const FVector MarkerRight=FMath::IsNearlyZero(M.SpinPeriod)?Right:
            Right.RotateAngleAxis(360.*FMath::Fmod(Now,double(M.SpinPeriod))/M.SpinPeriod,FVector::UpVector);
        auto Tri=[&](FVector2D A,FVector2D B,FVector2D D){int Base=Vertices.Num();for(auto V:{A,B,D}){Vertices.Add(Center+(MarkerRight*V.X+FVector::UpVector*V.Y)*MarkerScale);Normals.Add(FVector::ForwardVector);Colors.Add(M.Color);}Indices.Append({Base,Base+1,Base+2,Base+2,Base+1,Base});};
        auto Rect=[&](float L,float B,float R,float T){Tri({L,B},{R,B},{R,T});Tri({L,B},{R,T},{L,T});};
        if(M.Shape==TEXT("!")){Rect(-4,0,4,24);Rect(-4,-12,4,-5);}
        else if(M.Shape==TEXT("arrow")||M.Shape==TEXT("VerticalArrow")){Rect(-4,0,4,22);Tri({-14,0},{14,0},{0,-16});}
        else{Tri({0,16},{14,0},{0,-16});Tri({0,16},{0,-16},{-14,0});}
    }
    PluginMarkerMesh->SetWorldLocation(Origin);PluginMarkerMesh->CreateMeshSection_LinearColor(0,Vertices,Indices,Normals,{},Colors,{},false);
}
