#include "Mods/ACEPluginSubsystem.h"

#if PLATFORM_WINDOWS
#include "ACEPlayerController.h"
#include "Containers/Deque.h"
#include "ACEProfiling.h"
#include "Tests/ACEHuntProfile.h"
#include "ACERetailTurn.h"
#include "ACERetailCommandHelp.h"
#include "ACEWorldPresenterComponent.h"
#include "ACEWorldEntityActor.h"
#include "GameFramework/GameModeBase.h"
#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACERetailUILayout.h"
#include "UI/ACEUIResourceResolver.h"
#include "UI/ACERetailObjectNames.h"
#include "ACEClientSubsystem.h"
#include "ACEEquipmentRules.h"
#include "ACEInventoryRules.h"
#include "ACEDatSubsystem.h"
#include "Dat/ACEDatDatabase.h"
#include "ACESession.h"
#include "Mods/ACEWaypoint.h"
#include "ACEOpcodes.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SWindow.h"
#include "Misc/SecureHash.h"
#include "Async/Async.h"
#include "Algo/Reverse.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Base64.h"
#include "Mods/ACEDecalData.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Misc/ScopeExit.h"
#include "Mods/ACEDecalBar.h"
#include "Mods/ACEDecalSurface.h"
#include "Mods/ACEDecalInstallation.h"
#include "Windows/WindowsHWrapper.h"

// A separate, opt-in x86 process per client. No listening socket, shared chat
// files or DLL loading inside Unreal. The wire format is ASCII with UTF-8
// payloads in base64 so split pipe reads cannot corrupt multibyte characters.
struct FACEDecalHost
{
    FProcHandle Process;
    uint32 ProcessId=0;
    void* Read=nullptr;
    void* Write=nullptr;
    TFuture<bool> Writing;
    FString Incoming,Pending,Server;
    FString LastError,PluginPath,Fingerprint,EntryType;
    int32 Player=0;
    bool Ready=false,Displaying=false,WorldEvents=false,InterceptsChat=false;
    bool IsVirindiReporter=false;
    int32 MagFPS=0,MagBackgroundFPS=0;
    bool MagToolsOnline=false,MagIdentity=false,MagWaiting=false,MagWasSelecting=false;
    uint32 MagConnection=0,MagRevision=0;
    uint32 LastMagWindow=0;
    double MagRegionCheck=0;
    TMap<int32,FIntRect> MagRegions;
    static FString AccountKey(const FString& Name)
    {
        // Distinguish accounts for saved defaults without sharing login credentials.
        FTCHARToUTF8 Bytes(*Name);uint8 Digest[20];
        FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
        return TEXT("ACUnreal-")+BytesToHex(Digest,UE_ARRAY_COUNT(Digest));
    }
    FString MagServer,MagAccount,MagScope;
    TWeakPtr<FACESession> MagSession;
    int32 MagRetryCount=0;
    double MagRetryAfter=0;
    bool IsSelectorFilter() const { return Command==TEXT("mf") || Command==TEXT("tf"); }
    void SyncMagFilter(UACEClientSubsystem& C)
    {
        const auto S=C.GetSession();
        if(!IsSelectorFilter()||!Ready||!S)return;
        const auto State=C.GetSessionState();
        const bool Select=State==EACESessionState::CharacterSelect;
        const bool Active=Select||State==EACESessionState::EnteringWorld||State==EACESessionState::InWorld;
        const bool SameSession=MagSession.Pin()==S&&MagConnection==S->GetConnectionGeneration();
        if(!SameSession||!Active)
        {
            if(MagIdentity)Pending+=TEXT("MAGCLEAR\n");
            MagIdentity=false;MagWaiting=false;MagWasSelecting=false;MagRetryCount=0;MagRetryAfter=0;
            MagSession=S;MagConnection=S->GetConnectionGeneration();
        }
        if(!Active||S->GetServerName().IsEmpty()||S->GetAccountName().IsEmpty())return;
        const bool First=!MagIdentity;
        const bool NewAccount=!MagAccount.IsEmpty()&&(MagScope!=S->GetClientChannelScope()||MagAccount!=S->GetAccountName());
        if(NewAccount){Pending+=TEXT("MAGRESET\n");MagWasSelecting=MagWaiting=false;MagRetryAfter=0;MagRetryCount=0;}
        const bool Changed=First||MagRevision!=S->GetCharacterSelectionRevision()||NewAccount;
        if(Changed)
        {
            MagRevision=S->GetCharacterSelectionRevision();MagIdentity=true;
            MagServer=S->GetServerName();MagAccount=S->GetAccountName();
            MagScope=S->GetClientChannelScope();
            if(Select||First)
            {
                FString Roster=FString::Printf(TEXT("MAGROSTER\t%u\t%d\t%d\t%s\t%s"),Select?MagRevision:0u,
                    First&&Select?1:0,S->GetCharacterSlotCount(),*FBase64::Encode(AccountKey(MagAccount)),*FBase64::Encode(MagServer));
                for(const auto& R:S->GetCharacters())Roster+=FString::Printf(TEXT("\t%d\t%s\t%d"),R.CharacterId,*FBase64::Encode(R.Name.Left(128)),R.DeleteSeconds);
                Pending+=Roster+TEXT("\n");
            }
            if(Select)
            {
                MagWaiting=false;
                MagRetryAfter=S->GetRetryableEnterCharacter()?FPlatformTime::Seconds()+3:0;
                if(!MagRetryAfter)MagRetryCount=0;
            }
        }
        // The state can change between ticks without a new character-list packet.
        if(!MagWaiting&&((MagWasSelecting&&!Select)||(First&&State==EACESessionState::EnteringWorld)))
        {Pending+=TEXT("MAGSTART\n");MagWaiting=true;}
        MagWasSelecting=Select;
        // LOGIN (from SyncPlayer) precedes the materialization event. A filter
        // enabled on a character already in the world must not replay login macros.
        if(MagWaiting&&Player&&State==EACESessionState::InWorld&&!C.IsInPortalSpace())
        {Pending+=TEXT("MAGMATERIALIZED\n");MagWaiting=false;MagRetryCount=0;}
        if(Command==TEXT("mf")&&Select&&MagRetryAfter>0&&FPlatformTime::Seconds()>=MagRetryAfter)
        {
            MagRetryAfter=0;
            if(S->GetRetryableEnterCharacter()!=0&&MagRetryCount<3){++MagRetryCount;C.EnterWorld(S->GetRetryableEnterCharacter());}
        }
    }
    bool EnterMagCharacter(UACEClientSubsystem& C,const FString& Line)
    {
        TArray<FString> F; Line.ParseIntoArray(F,TEXT("\t"),false);
        uint32 Revision=0;int32 Id=0;
        const auto S=C.GetSession();
        if(!IsSelectorFilter()||!Ready||!S||MagSession.Pin()!=S||!MagIdentity||
            C.GetSessionState()!=EACESessionState::CharacterSelect||S->GetConnectionGeneration()!=MagConnection||
            S->GetAccountName()!=MagAccount||S->GetServerName()!=MagServer||F.Num()!=3||
            !LexTryParseString(Revision,*F[1])||Revision!=S->GetCharacterSelectionRevision()||Revision!=MagRevision||
            !LexTryParseString(Id,*F[2]))return false;
        return C.EnterWorld(Id); // verifies ownership, deletion and pending character operations
    }
    bool WantsWire=false,WireOverflow=false,StorageBatch=false;
    bool WantsRoster=false,WantsOrientation=false;
    uint32 KeymapRevision=MAX_uint32;
    FString LastRegions,DataPath;
    FDelegateHandle WireHandle;
    struct FWireRecord {bool Inbound;TArray<uint8> Bytes;FString BeforeDispatch;};
    TDeque<FWireRecord> WireQueue;
    int32 WireBytes=0;
    void QueueWire(bool Inbound,const TArray<uint8>& Bytes)
    {
        if(!Player || WireOverflow)return;
        if(Bytes.Num()>4*1024*1024-WireBytes){WireOverflow=true;return;}
        WireQueue.PushLast({Inbound,Bytes,{}});WireBytes+=Bytes.Num();
    }
    int32 WireOffset=0;
    void DrainWire()
    {
        if(Entering)return;
        while(!WireQueue.IsEmpty())
        {
            if(Pending.Len()>=24000)break;
            auto& Record=WireQueue.First();
            if(WireOffset==0)Pending+=Record.BeforeDispatch;
            const int32 N=FMath::Min(12000,Record.Bytes.Num()-WireOffset);
            const bool Last=WireOffset+N==Record.Bytes.Num();
            Pending+=FString::Printf(TEXT("WIRE\t%d\t%d\t%s\n"),Record.Inbound?1:0,Last?1:0,
                *FBase64::Encode(Record.Bytes.GetData()+WireOffset,N));
            WireOffset+=N;
            if(Last){WireBytes-=WireOffset;WireOffset=0;WireQueue.PopFirst();}
        }
        if(StorageBatch && WireQueue.IsEmpty())
        {
            Pending+=TEXT("STORAGEEND\n");
            StorageBatch=false;
        }
    }
    void Desktop(UACEClientSubsystem& Client)
    {
        auto* GI=Client.GetGameInstance();
        auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
        const auto* Portal=Dat?Dat->GetPortalDat():nullptr;
        const FString Source=Portal&&!Portal->GetFilePath().IsEmpty()?FPaths::ConvertRelativePathToFull(Portal->GetFilePath()):FString();
        if(DataPath!=Source){DataPath=Source;Pending+=TEXT("DATPATH\t")+FBase64::Encode(Source)+TEXT("\n");}
        if(auto* PC=Cast<AACEPlayerController>(GI->GetFirstLocalPlayerController()))
        {
            int32 W,H;PC->GetViewportSize(W,H);
            const FIntRect Rect=PC->GetWorldViewPixels();
            const FString Regions=FString::Printf(TEXT("REGIONS\t%d\t%d\t%d\t%d\t%d\t%d\n"),W,H,Rect.Min.X,Rect.Min.Y,Rect.Width(),Rect.Height());
            if(Regions!=LastRegions){LastRegions=Regions;Pending+=Regions;}
            if(Command==TEXT("mt"))
            {
                const auto* VP=GI->GetGameViewportClient();
                const auto Window=VP&&GI->GetWorld()&&GI->GetWorld()->WorldType==EWorldType::Game?VP->GetWindow():nullptr;
                const uint32 Handle=Window&&Window->GetNativeWindow()?uint32(UPTRINT(Window->GetNativeWindow()->GetOSWindowHandle())):0;
                if(Handle!=LastMagWindow){LastMagWindow=Handle;Pending+=FString::Printf(TEXT("MAGWINDOW\t%u\n"),Handle);}
            }
            if(Command==TEXT("mt") || Command==TEXT("vwt"))
            {
                if(auto* Binder=PC->GetActionDeckBinder();Binder&&FPlatformTime::Seconds()>=MagRegionCheck)
                {
                    MagRegionCheck=FPlatformTime::Seconds()+.25;
                    for(const auto& Window:ACERetailUILayout::Windows)
                    {
                        const int32 Id=Window.DecalId;
                        if(Command==TEXT("mt") && Id!=268436991 && Id!=268436993)continue;
                        const auto Region=Binder->GetDecalRegion(Window.Element,Command==TEXT("vwt"));
                        const auto* Old=MagRegions.Find(Id);
                        if(!Old||*Old!=Region){MagRegions.Add(Id,Region);Pending+=FString::Printf(TEXT("UIREGION\t%d\t%d\t%d\t%d\t%d\n"),Id,Region.Min.X,Region.Min.Y,Region.Width(),Region.Height());}
                    }
                }
            }
        }
        if(KeymapRevision!=ACEInputBindings::LiveRevision())
        {
            KeymapRevision=ACEInputBindings::LiveRevision();Pending+=ACEDecalData::Keymap();
        }
    }
    FString Command;
    TSet<FString> CommandPrefixes;
    void RegisterCommandPrefix(const FString& Prefix)
    {
        if(!Command.IsEmpty()||Prefix.Len()<2||Prefix.Len()>24||CommandPrefixes.Num()>=8)return;
        for(TCHAR Ch:Prefix)if(!FChar::IsAlnum(Ch))return;
        if(Prefix.StartsWith(TEXT("acue"))||ACERetailCommandHelp::Find(Prefix))return;
        CommandPrefixes.Add(Prefix);
    }
    TMap<int32,TSharedPtr<ACEDecalBar::FEntry>> Entries;
    TMap<int32,TSharedPtr<FACEDecalSurface>> Surfaces;
    FString ViewData;
    int32 BuildingView=0;
    bool ViewRequest=false;
    double NextViews=0;
    TMap<int32,FACEPluginMarker> Markers;
    TMap<int32,FString> KeyBindings;
    TMap<int32,int32> ChangedChords;
    TSet<FString> PublishedKeys;
    bool KeyEditor=false;
    double NextKeySync=0;
    FString SharedRole,SharedState;
    // Results wake a synchronous caller on its pipe reader. Ordinary game
    // records must remain FIFO, but occupy a separate write budget.
    FString SharedReplies;
    int32 SharedEpoch=0;
    TSet<FString> SharedSubscriptions;
    TMap<FString,FString> SharedSent;
    void QueueSharedReply(const FString& Provider,const FString& Request,const FString& Body)
    {
        if(SharedReplies.Len()+Provider.Len()+Request.Len()+Body.Len()+16>256*1024)
        {
            WireOverflow=true;
            return;
        }
        SharedReplies+=TEXT("SHAREDRESULT\t")+Provider+TEXT("\t")+Request+TEXT("\t")+Body+TEXT("\n");
    }
    void SyncShared(const TMap<FString,TSharedPtr<FACEDecalHost>>& Hosts)
    {
        if(!Ready||SharedSubscriptions.IsEmpty()||Pending.Len()>=24000)return;
        for(const FString& Role:SharedSubscriptions)
        {
            FString Record=TEXT("SHAREDSTATE\t")+Role+TEXT("\t0\t")+FBase64::Encode(TEXT("{\"online\":false,\"player\":0}"))+TEXT("\n");
            for(const auto& Pair:Hosts)
            {
                const auto& Source=Pair.Value;
                if(Source&&Source->Ready&&Source->SharedRole==Role&&!Source->SharedState.IsEmpty()&&Player&&Source->Player==Player&&Source->Server==Server&&
                    FPlatformProcess::IsProcRunning(Source->Process))
                {
                    Record=TEXT("SHAREDSTATE\t")+Role+TEXT("\t")+FString::FromInt(Source->ProcessId)+TEXT("\t")+Source->SharedState+TEXT("\n");break;
                }
            }
            if(SharedSent.FindRef(Role)!=Record)
            {
                SharedSent.Add(Role,Record);Pending+=Record;
                NextViews=0; // Ask for the view after its shared-state callback runs.
            }
        }
    }
    void ReceiveShared(const FString& Line,const TMap<FString,TSharedPtr<FACEDecalHost>>& Hosts)
    {
        if(!Ready||Line.Len()>256*1024)return;
        TArray<FString> Fields;Line.ParseIntoArray(Fields,TEXT("\t"),false);
        // The helper reports the service contracts used by its loaded assemblies.
        // Do not infer them from the plugin name or expose unrelated peer state.
        if(Fields.Num()==2&&Fields[0]==TEXT("SHAREDWANT"))
        {
            if(Fields[1]!=SharedRole&&(Fields[1]==TEXT("uTank2")||Fields[1]==TEXT("VirindiItemTool")))
                SharedSubscriptions.Add(Fields[1]);
            return;
        }
        if(Fields.Num()==5&&Fields[0]==TEXT("SHAREDRESULT")&&!SharedRole.IsEmpty())
        {
            FGuid RequestId;if(!FGuid::ParseExact(Fields[3],EGuidFormats::Digits,RequestId))return;
            uint32 Recipient=0;int32 RecipientEpoch=0,ReplyEpoch=0;
            FString Json;TSharedPtr<FJsonObject> Reply;
            if(!LexTryParseString(Recipient,*Fields[1])||!LexTryParseString(RecipientEpoch,*Fields[2])||
                !FBase64::Decode(Fields[4],Json)||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Reply)||!Reply||
                !Reply->TryGetNumberField(TEXT("epoch"),ReplyEpoch)||ReplyEpoch!=SharedEpoch)return;
            for(const auto& Pair:Hosts)
            {
                const auto& Target=Pair.Value;
                if(Target&&Target->Ready&&Target->SharedSubscriptions.Contains(SharedRole)&&Target->ProcessId==Recipient&&Target->SharedEpoch==RecipientEpoch&&
                    Player&&Target->Player==Player&&Target->Server==Server&&FPlatformProcess::IsProcRunning(Target->Process))
                {Target->QueueSharedReply(FString::FromInt(ProcessId),Fields[3],Fields[4]);return;}
            }
            return;
        }
        if(Fields.Num()==5&&Fields[0]==TEXT("SHAREDQUERY")&&!SharedSubscriptions.IsEmpty())
        {
            FGuid RequestId;if(!FGuid::ParseExact(Fields[3],EGuidFormats::Digits,RequestId))return;
            uint32 Provider=0;int32 Character=0,ProviderEpoch=0;
            FString Json;TSharedPtr<FJsonObject> Query;
            if(!LexTryParseString(Provider,*Fields[1])||!LexTryParseString(Character,*Fields[2])||
                !FBase64::Decode(Fields[4],Json)||!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Query)||!Query||
                !Query->TryGetNumberField(TEXT("epoch"),ProviderEpoch))return;
            if(!Character||Character!=Player)
            {
                QueueSharedReply(Fields[1],Fields[3],FBase64::Encode(TEXT("{\"error\":\"The requesting plugin changed characters.\"}")));
                return;
            }
            const FString Forward=TEXT("SHAREDQUERY\t")+FString::FromInt(ProcessId)+TEXT("\t")+FString::FromInt(SharedEpoch)+TEXT("\t")+Fields[3]+TEXT("\t")+Fields[4]+TEXT("\n");
            for(const auto& Pair:Hosts)
            {
                const auto& Target=Pair.Value;
                if(Target&&Target->Ready&&SharedSubscriptions.Contains(Target->SharedRole)&&Target->ProcessId==Provider&&Target->SharedEpoch==ProviderEpoch&&
                    Target->Player==Player&&Target->Server==Server&&Target->Pending.Len()+Forward.Len()<65536&&FPlatformProcess::IsProcRunning(Target->Process))
                {Target->Pending+=Forward;return;}
            }
            QueueSharedReply(Fields[1],Fields[3],FBase64::Encode(TEXT("{\"error\":\"The required plugin is unavailable or busy.\"}")));
            return;
        }
        if(Fields.Num()==3&&Fields[0]==TEXT("SHAREDSTATE")&&!SharedRole.IsEmpty()&&Fields[1]==SharedRole)
        {
            FString Json;TSharedPtr<FJsonObject> State;int32 StatePlayer=0,StateEpoch=0;
            if(FBase64::Decode(Fields[2],Json)&&FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),State)&&State&&
                State->TryGetNumberField(TEXT("player"),StatePlayer)&&State->TryGetNumberField(TEXT("epoch"),StateEpoch)&&StatePlayer==Player&&StateEpoch==SharedEpoch)
                SharedState=Fields[2];
            return;
        }
        uint32 Provider=0;int32 Character=0;
        if(!SharedSubscriptions.Contains(TEXT("uTank2"))||Fields.Num()!=4||Fields[0]!=TEXT("SHAREDCALL")||!LexTryParseString(Provider,*Fields[1])||
            !LexTryParseString(Character,*Fields[2])||Character==0||Character!=Player)return;
        const FString Forward=TEXT("SHAREDCALL\t")+Fields[2]+TEXT("\t")+Fields[3]+TEXT("\n");
        for(const auto& Pair:Hosts)
        {
            const auto& Target=Pair.Value;
            if(Target&&Target->Ready&&Target->SharedRole==TEXT("uTank2")&&Target->ProcessId==Provider&&Target->Player==Player&&Target->Server==Server&&
                Target->Pending.Len()+Forward.Len()<65536&&FPlatformProcess::IsProcRunning(Target->Process))
            {Target->Pending+=Forward;return;}
        }
        Pending+=TEXT("SHAREDERROR\t")+FBase64::Encode(TEXT("Virindi Tank is unavailable or busy. Try MiniRemote again."))+TEXT("\n");
    }

    void SyncKeyEditor(const TMap<FString,TSharedPtr<FACEDecalHost>>& Hosts)
    {
        const double Now=FPlatformTime::Seconds();
        if(!KeyEditor||Now<NextKeySync||Pending.Len()>=24000)return;
        NextKeySync=Now+0.25;
        TSet<FString> Current;
        for(const auto& Pair:Hosts)
        {
            const auto& Owner=Pair.Value;
            if(!Owner||Owner.Get()==this)continue;
            for(const auto& Binding:Owner->KeyBindings)
            {
                const FString Token=FString::Printf(TEXT("%u.%d"),Owner->ProcessId,Binding.Key);
                Current.Add(Token);
                if(!PublishedKeys.Contains(Token)&&PublishedKeys.Num()<512&&Pending.Len()<24000)
                {
                    PublishedKeys.Add(Token);
                    Pending+=TEXT("BIND\t")+Token+TEXT("\t")+Binding.Value+TEXT("\n");
                }
            }
        }
        for(auto It=PublishedKeys.CreateIterator();It;++It)
        {
            if(Current.Contains(*It))continue;
            Pending+=TEXT("UNBIND\t")+*It+TEXT("\n");
            It.RemoveCurrent();
        }
    }

    void ReceiveKey(const FString& Line,const TMap<FString,TSharedPtr<FACEDecalHost>>& Hosts)
    {
        if(!Ready||Line.Len()>2048)return;
        TArray<FString> Fields;
        Line.ParseIntoArray(Fields,TEXT("\t"),false);
        if(Fields.Num()<2)return;
        int32 Id=0,Chord=0;
        if(Fields[0]==TEXT("KEYSET"))
        {
            FString SourcePid,Key;
            uint32 Pid=0;
            if(!KeyEditor||Fields.Num()!=3||!PublishedKeys.Contains(Fields[1])||
                !Fields[1].Split(TEXT("."),&SourcePid,&Key)||!LexTryParseString(Pid,*SourcePid)||!LexTryParseString(Id,*Key)||
                !LexTryParseString(Chord,*Fields[2])||Chord<0||(Chord&~0x700ff)!=0)return;
            for(const auto& Pair:Hosts)
            {
                const auto& Owner=Pair.Value;
                if(Owner&&Owner->ProcessId==Pid&&Owner->KeyBindings.Contains(Id))
                {
                    Owner->ChangedChords.Add(Id,Chord);
                    break;
                }
            }
            return;
        }
        if(!LexTryParseString(Id,*Fields[1])||Id<=0)return;
        if(Fields[0]==TEXT("KEYDROP")&&Fields.Num()==2){KeyBindings.Remove(Id);ChangedChords.Remove(Id);return;}
        FString Owner,Name,Description;
        if(Fields[0]!=TEXT("KEYADD")||Fields.Num()!=7||KeyBindings.Num()>=128||KeyBindings.Contains(Id)||
            !FBase64::Decode(Fields[2],Owner)||Owner.IsEmpty()||!FBase64::Decode(Fields[3],Name)||Name.IsEmpty()||
            (!Fields[4].IsEmpty()&&!FBase64::Decode(Fields[4],Description))||!LexTryParseString(Chord,*Fields[5])||
            (Fields[6]!=TEXT("0")&&Fields[6]!=TEXT("1")))return;
        KeyBindings.Add(Id,FString::Join(TArrayView<const FString>(Fields).RightChop(2),TEXT("\t")));
    }
    int32 LastSortItem=0,LastSortContainer=0,LastSortSlot=INDEX_NONE;
    double NextSortRetry=0;
    FACEPluginTerrain Terrain;
    TArray<ACEDecalInstallation::FRegistration> Registry;
    int32 RegistryIndex=INDEX_NONE;
    bool RegistryRequested=false;
    TArray<uint32> PortalImageIds;
    int32 PortalImageIndex=0;
    TSet<uint32> RequestedArt;
    TArray<uint32> PendingArt;

    void SupplyHudIcon(UACEDatSubsystem* Dat)
    {
        if(PendingArt.IsEmpty()||Pending.Len()>=24000)return;
        uint32 Id=PendingArt.Pop();
        auto* Resolver=Dat?Dat->GetTextureResolver():nullptr;
        FACEDatTexture Source;
        FACEDatDecodedSurface Icon;
        if(!Resolver||!Resolver->LoadTextureForUi(Id,Source)||!Resolver->DecodeTextureForUi(Source,Icon)||
            Icon.Width<=0||Icon.Height<=0||Icon.Pixels.Num()!=int64(Icon.Width)*Icon.Height)return;
        const int32 W=FMath::Min(Icon.Width,256),H=FMath::Min(Icon.Height,256);
        TArray<FColor> Pixels; Pixels.Reserve(W*H);
        for(int32 Y=0;Y<H;++Y)for(int32 X=0;X<W;++X)
            Pixels.Add(Icon.Pixels[(Y*Icon.Height/H)*Icon.Width+X*Icon.Width/W]);
        Pending+=FString::Printf(TEXT("HUDART\t%u\t%d\t%d\t%s\n"),Id,W,H,
            *FBase64::Encode(reinterpret_cast<const uint8*>(Pixels.GetData()),Pixels.Num()*4));
    }
    TArray<uint32> SpellIds;
    TArray<FString> ReferenceRows;
    int32 TableIndex=0;
    bool LoadingTables=false,Entering=false;
    double NextObjects=0,NextSkills=0,ActionWindow=0;
    int32 Actions=0,HealthQueries=0;
    struct FSentObject { uint32 HeaderHash; int32 PhysicsState; };
    TMap<int32,FSentObject> Sent;
    TMap<int32,FACEPosition> SentPositions;
    FString LastState,LastSkills,LastAuras;
    using FShortcuts=TArray<int32,TInlineAllocator<FACESession::NumItemShortcuts>>;
    FShortcuts LastShortcuts;
    bool RestartOnLogoffComplete=false;
    bool LogoffRequested=false;
    uint64 LastAllegianceRevision=0;
    TArray<int32> LastSpellbook;
    int32 ReportedGroundContainer=0;
    int32 LastCell=0;
    bool InPortal=false;
    TWeakPtr<FACESession> CastingSession;
    uint64 LastManualIdentifySerial=0;
    bool WantsIdCompletion=false;
    bool WantsChatClicks=false;
    FDelegateHandle SpellHandle, HealthHandle, ContentsHandle, CreateHandle, CloseHandle, DeathHandle, PhysicsStateHandle, AppraisalHandle, StringHandle;

    void OnObjectString(int32 Guid,uint32 Key,const FString* Value)
    {
        // WorldFilter-only plugins don't request the full network stream.
        if(!Player || !Sent.Contains(Guid) || (WantsWire && !Entering))return;
        Pending+=FString::Printf(TEXT("OBJSTRING\t%d\t%d\t%d\t%s\n"),Guid,int32(Key),Value?1:0,
            Value?*FBase64::Encode(*Value):TEXT(""));
    }

    void OnPhysicsState(int32 Guid,int32 State)
    {
        auto* Last=Sent.Find(Guid);
        if(!Last || Last->PhysicsState==State)return;
        Last->PhysicsState=State;
        Pending+=FString::Printf(TEXT("PHYSICS\t%d\t%d\n"),Guid,State);
    }

    void OnPlayerDeath(const FString& Message)
    {
        if(Player&&!Entering)Pending+=TEXT("DEATH\t")+FBase64::Encode(Message)+TEXT("\n");
    }

    void OnCast(int32 Spell,int32 Target)
    {
        if(Player&&!Entering&&Pending.Len()<32000)
            Pending+=FString::Printf(TEXT("CAST\t%d\t%d\n"),Spell,Target);
    }

    void OnHealth(int32 Guid,float Fraction)
    {
        if(Player&&!Entering)
            Pending+=FString::Printf(TEXT("HEALTH\t%d\t%.9g\n"),Guid,Fraction);
    }

    void Detach()
    {
        if(auto Session=CastingSession.Pin())
        {
            Session->OnSpellCastRequested.Remove(SpellHandle);
            Session->OnObjectHealth.Remove(HealthHandle);
            Session->OnPhysicsStateUpdate.Remove(PhysicsStateHandle);
            Session->OnContainerContentsReceived.Remove(ContentsHandle);
            Session->OnObjectCreated.Remove(CreateHandle);
            Session->OnAppraisal.Remove(AppraisalHandle);
            Session->OnObjectStringQuality.Remove(StringHandle);
            Session->OnCloseGroundContainer.Remove(CloseHandle);
            Session->OnPlayerDeath.Remove(DeathHandle);
            Session->OnWorldMessage.Remove(WireHandle);
        }
        CastingSession.Reset();
        SpellHandle.Reset();
        HealthHandle.Reset();
        ReportedGroundContainer=0;
    }

    // vTank looks up spells outside the player's spellbook during Startup.
    // Send the client's already parsed DAT tables once, in bounded batches.
    bool Tables(UACEDatSubsystem* Dat)
    {
        if(!Dat||!Dat->EnsureSpellTableLoaded())return false;
        if(SpellIds.IsEmpty())
        {
            Dat->SpellInfoCache.GenerateKeyArray(SpellIds);
            SpellIds.Sort();
            for(const auto& C:Dat->GetSpellComponents())
                ReferenceRows.Add(FString::Printf(TEXT("COMPONENT\t%u\t%s\t%u\t%s\t%u\t%u\t%d\t%.9g\t%.9g\n"),
                    C.ComponentId,*FBase64::Encode(C.Name),C.Type,*FBase64::Encode(C.SpellWord),C.IconDid,
                    C.Category,int32(C.GestureId),C.GestureSpeed,C.BurnRate));
            if(Dat->EnsureSkillTableLoaded())
                for(const auto& Pair:Dat->SkillInfoCache)
                {
                    const auto& S=Pair.Value;
                    ReferenceRows.Add(FString::Printf(TEXT("SKILLDEF\t%u\t%s\t%s\t%u\t%u\t%u\t%u\t%u\n"),
                        Pair.Key,*FBase64::Encode(S.Name),*FBase64::Encode(S.Description),S.TrainedCost,S.SpecializedCost,S.FormulaAttr1,S.FormulaAttr2,S.FormulaZ));
                }
            if(auto* Resources=Dat->GetUiResources())
                for(const auto& Pair:Resources->ResolveEnumStrings(0x10000005))
                    ReferenceRows.Add(FString::Printf(TEXT("SPECIES\t%u\t%s\n"),Pair.Key,*FBase64::Encode(Pair.Value.Replace(TEXT("_"),TEXT(" ")))));
            for(uint32 Id=1;Id<=77;++Id)
                ReferenceRows.Add(FString::Printf(TEXT("MATERIAL\t%u\t%s\n"),Id,*FBase64::Encode(FString(ACERetailObjectNames::GetMaterialTypeName(Id)))));
            Algo::Reverse(ReferenceRows);
        }
        while(!ReferenceRows.IsEmpty() && Pending.Len()<32000)
            Pending+=ReferenceRows.Pop(EAllowShrinking::No);
        while(TableIndex<SpellIds.Num() && Pending.Len()<32000)
        {
            const uint32 Id=SpellIds[TableIndex++];
            const auto* S=Dat->SpellInfoCache.Find(Id);
            if(!S||S->Name.IsEmpty())continue;
            Pending+=FString::Printf(TEXT("SPELL\t%u\t%s\t%u\t%u\t%u\t%u\t%.3f\t"),Id,*FBase64::Encode(S->Name),S->School,S->Category,S->Bitfield,S->Power,S->Duration);
            for(uint32 Part:S->Formula)if(Part)Pending+=FString::FromInt(int32(Part))+TEXT(",");
            Pending+=FString::Printf(TEXT("\t%.9g\t%.9g\n"),S->BaseRange,S->RangeMod);
        }
        if(ReferenceRows.IsEmpty() && TableIndex>=SpellIds.Num())
        {
            Pending+=TEXT("ENDTABLES\n");
            LoadingTables=false;
            SpellIds.Empty();
            ReferenceRows.Empty();
            TableIndex=0;
        }
        return true;
    }

    static int32 ClassOf(const FACEWorldObject& O)
    {
        if(O.bIsPlayer||O.bIsSelf)return 24;
        if(O.IsVendor())return 25;
        if(O.IsDoor())return 26;
        if(O.IsCorpse())return 27;
        if(O.IsLifeStone())return 28;
        if(O.ObjectDescriptionFlags&0x8000)return 6; // food
        if(O.ObjectDescriptionFlags&0x10000)return 29; // healing kit
        if(O.ObjectDescriptionFlags&0x20000)return 30; // lockpick
        if(O.ObjectDescriptionFlags&0x40000)return 14; // portal
        if(O.ObjectDescriptionFlags&0x800000)return 38; // spell focus
        if((O.ItemType&ACEItemType::Writable)&&(O.CreateFlags1&0x400000))return 42; // spell scroll
        if(O.ItemType&ACEItemType::Creature)return O.IsAttackable()&&!O.PetOwnerId&&!O.bDying?5:37;
        if(O.ItemType&ACEItemType::Caster)return 31;
        // ItemType is a mask. The corresponding Decal ObjectClass is an ordinal.
        static constexpr int32 Classes[]={1,2,3,4,5,6,7,8,9,10,32,11,12,33,13,31,14,8,15,16,41,17,18,19,20,21,22,23,28,40,39,8};
        return O.ItemType?Classes[FMath::CountTrailingZeros(uint32(O.ItemType))]:0;
    }

    void Appraisal(const FACEAppraisalInfo& Info,const FACEWorldObject* Object=nullptr)
    {
        if(!Info.bSuccess){Pending+=FString::Printf(TEXT("IDFAIL\t%d\n"),Info.ObjectGuid);return;}
        FString Fields;
        for(const auto& Pair:Info.IntProperties)
        {
            if(Object&&((Pair.Key==107&&Object->ItemCurrentMana!=-1)||(Pair.Key==108&&Object->ItemMaximumMana!=-1)))continue;
            Fields+=FString::Printf(TEXT("\tI%u\t%d"),Pair.Key,Pair.Value);
        }
        // A public mana update can be newer than the cached appraisal when a plugin starts.
        if(Object&&Object->ItemCurrentMana>=0)Fields+=FString::Printf(TEXT("\tI107\t%d"),Object->ItemCurrentMana);
        if(Object&&Object->ItemMaximumMana>=0)Fields+=FString::Printf(TEXT("\tI108\t%d"),Object->ItemMaximumMana);
        for(const auto& Pair:Info.Int64Properties)
            Fields+=FString::Printf(TEXT("\tQ%u\t%llu"),Pair.Key,Pair.Value);
        for(const auto& Pair:Info.DataIdProperties)
            Fields+=FString::Printf(TEXT("\tR%u\t%d"),Pair.Key,int32(Pair.Value));
        if(Info.ArmorResistances.Num()==8)
        {
            Fields+=TEXT("\tH0\t");
            for(int32 I=0;I<Info.ArmorResistances.Num();++I)
                Fields+=FString::Printf(TEXT("%s%.9g"),I?TEXT(":"):TEXT(""),Info.ArmorResistances[I]);
        }
        for(const auto& Pair:Info.FloatProperties)
            Fields+=FString::Printf(TEXT("\tD%u\t%.9g"),Pair.Key,Pair.Value);
        for(const auto& Pair:Info.StringProperties)
            Fields+=FString::Printf(TEXT("\tS%u\t%s"),Pair.Key,*FBase64::Encode(Pair.Value.Left(512)));
        for(const auto& Pair:Info.BoolProperties)
            Fields+=FString::Printf(TEXT("\tB%u\t%d"),Pair.Key,int32(Pair.Value));
        for(int32 Spell:Info.SpellBookEntries.IsEmpty()?Info.SpellIds:Info.SpellBookEntries)
            Fields+=FString::Printf(TEXT("\t%c0\t%d"),Spell<0?'A':'P',int32(uint32(Spell)&0x7fffffff));
        if(Info.bHasWeaponProfile)
            Fields+=FString::Printf(TEXT("\tI218103839\t%d\tI218103840\t%d\tI218103841\t%d\tI218103842\t%d"),
                Info.WeaponTime,Info.WeaponSkill,Info.DamageType,Info.Damage);
        if(Info.bHasCreatureHealth||Info.bHasCreatureAttributes)
            Fields+=FString::Printf(TEXT("\tC0\t%u:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d:%d"),
                Info.CreatureProfileFlags,Info.Health,Info.MaxHealth,Info.Strength,Info.Endurance,Info.Quickness,Info.Coordination,Info.Focus,Info.Self,
                Info.Stamina,Info.Mana,Info.MaxStamina,Info.MaxMana,Info.AttributeHighlights,Info.AttributeColors);
        if(Info.bHasWeaponProfile)
            Fields+=FString::Printf(TEXT("\tW0\t%d:%d:%d:%d:%.9g:%.9g:%.9g:%.9g"),Info.DamageType,Info.WeaponTime,Info.WeaponSkill,
                Info.Damage,Info.DamageVariance,Info.WeaponDamageMod,Info.WeaponMaxVelocity,Info.WeaponOffense);
        if(Info.ReceivedUnixSeconds)Fields+=FString::Printf(TEXT("\tT0\t%lld"),Info.ReceivedUnixSeconds);
        Pending+=FString::Printf(TEXT("IDENT\t%d%s\n"),Info.ObjectGuid,*Fields);
    }

    // Decal's LongValueKey and the optional PublicWeenieDesc bit that makes zero meaningful.
    struct FHeaderKey { int32 Key; uint32 Flag; uint32 Flag2=0; };
    static constexpr FHeaderKey HeaderKeys[]={
        {218103808,0},{218103809,0},{218103810,0x4000},{218103811,0},{218103812,2},{218103813,4},
        {218103814,0x1000},{218103815,0x2000},{218103816,0x400000},{218103817,0},{218103818,0x8000},
        {218103819,0x20000},{218103820,0x40},{218103821,0x40000},{218103822,0x10000},
        {218103834,0},{19,8},{5,0x200000},{131,0x80000000},{218103843,0x10},{218103826,0x80000},
        {218103824,0x80},{218103825,0x100},{218103823,0x200},{92,0x400},{91,0x800},
        {95,0x100000},{133,0x800000},{218103827,0x2000000},{218103828,0x10000000},
        {218103829,0x20000000},{218103846,0x8000000},{218103849,0x40000000},
        {218103833,0},{218103850,0,1},{280,0,2}};
    using FHeaderValues=int32[UE_ARRAY_COUNT(HeaderKeys)];
    static void HeaderFields(const FACEWorldObject& O,FHeaderValues& Meta)
    {
        const int32 Values[]={O.WeenieClassId,O.IconId,O.ContainerId,O.Position.CellId,O.ItemsCapacity,O.ContainersCapacity,
                O.StackSize,O.MaxStackSize,O.SpellDID,O.PlacementPosition,O.WielderId,int32(O.CurrentWieldedLocation),O.MonarchGuid,O.ClothingPriority,
                int32(O.ValidLocations),O.ItemType,O.Value,O.Burden,O.MaterialType,O.ItemUseable,O.TargetType,O.UiEffects,
                O.AmmoType,O.CombatUse,O.Structure,O.MaxStructure,O.RadarBlipColor,O.RadarBehavior,O.HouseOwnerId,
                O.HookType,int32(O.HookItemTypes),O.PublicPhysicsScript,O.IconOverlayId,int32(O.CreateFlags2),O.IconUnderlayId,O.CooldownId};
        static_assert(UE_ARRAY_COUNT(Values)==UE_ARRAY_COUNT(Meta));
        FMemory::Memcpy(Meta,Values,sizeof(Values));
    }

    void AppendObjectRecord(const FACEWorldObject& O,int32 Class,const FHeaderValues& Meta,const FACEPosition& P,bool Stock=false,float Height=0.f)
    {
        if(!Stock && !Entering && WantsWire && !StorageBatch && !WireQueue.IsEmpty())
        {
            // Plugins can consult their own network tracker inside StorageChange.
            // Hold those notifications until the queued containment replies have arrived.
            Pending+=TEXT("STORAGEBEGIN\n");
            StorageBatch=true;
        }
        const auto Coords=ACEWaypoint::Coordinates(P);
        Pending+=FString::Printf(TEXT("%s\t%d\t%s\t%d\t%d\t%d\t%.6f\t%.6f\t%.4f\t%.4f\t%.4f"),
            Stock?TEXT("STOCK"):TEXT("OBJECT"),O.Guid,*FBase64::Encode(O.Name.Left(256)),Class,O.ContainerId?O.ContainerId:O.WielderId,O.IconId,
            Coords.Y,Coords.X,P.Location.X,P.Location.Y,P.Location.Z);
        if(WantsOrientation && !Stock && !O.ContainerId && !O.WielderId && P.IsValid())
        {
            Pending+=TEXT("\tROT");
            AppendRotation(P);
        }
        for(int32 I=0;I<UE_ARRAY_COUNT(HeaderKeys);++I)
            if(Meta[I]||(O.CreateFlags1&HeaderKeys[I].Flag)||(O.CreateFlags2&HeaderKeys[I].Flag2)||I==0||I==9)
                Pending+=FString::Printf(TEXT("\t%d\t%d"),HeaderKeys[I].Key,Meta[I]);
        if(O.ItemCurrentMana>=0)Pending+=FString::Printf(TEXT("\t107\t%d"),O.ItemCurrentMana);
        if(O.ItemMaximumMana>=0)Pending+=FString::Printf(TEXT("\t108\t%d"),O.ItemMaximumMana);
        if(O.ItemCurrentMana==-2)Pending+=TEXT("\tREMOVED\t107");
        if(O.ItemMaximumMana==-2)Pending+=TEXT("\tREMOVED\t108");
        if(O.CreateFlags1&1)Pending+=TEXT("\tPLURAL\t")+FBase64::Encode(O.PluralName.Left(256));
        if(O.CreateFlags1&0x20)Pending+=FString::Printf(TEXT("\tRADIUS\t%.9g"),O.UseRadius);
        if(Height>0.f&&FMath::IsFinite(Height))Pending+=FString::Printf(TEXT("\tHEIGHT\t%.9g"),Height);
        if(O.CreateFlags1&0x1000000)Pending+=FString::Printf(TEXT("\tWORK\t%.9g"),O.SalvageWorkmanship);
        if(O.CreateFlags2&4)Pending+=FString::Printf(TEXT("\tCOOLDOWN\t%.17g"),O.CooldownDuration);
        if(O.CreateFlags2&8)Pending+=FString::Printf(TEXT("\tPETOWNER\t%d"),O.PetOwnerId);
        Pending+=FString::Printf(TEXT("\tDESC\t%d\t%d\t%d"),int32(O.CreateFlags1),int32(O.PhysicsDataFlags),int32(O.ObjectDescriptionFlags));
        if(Stock)Pending+=FString::Printf(TEXT("\t%d"),O.VendorQuantityAvailable);
        else
        {
            if(!O.Appearance.DecalModelData.IsEmpty())
                Pending+=TEXT("\tMODEL\t")+FBase64::Encode(O.Appearance.DecalModelData);
            Pending+=FString::Printf(TEXT("\tPHYSICS\t%d"),O.PhysicsState);
        }
        Pending+=TEXT("\n");
    }

    uint64 LastQuote=0;
    int32 LastVendor=0,NextStock=INDEX_NONE;
    void VendorStock(const FACESession& Session)
    {
        const int32 Vendor=Session.GetOpenVendorGuid();
        if(Vendor!=LastVendor||LastQuote!=Session.GetVendorQuoteRevision())
        {
            LastQuote=Session.GetVendorQuoteRevision();
            LastVendor=Vendor;
            NextStock=Vendor?0:INDEX_NONE;
            Pending+=FString::Printf(TEXT("VENDOR\t%d\t%d\t%d\t%d\t%d\t%.9g\t%.9g\n"),Vendor,
                int32(Session.GetVendorItemTypes()),Session.GetVendorMinValue(),Session.GetVendorMaxValue(),
                int32(Session.GetVendorDealMagic()),Session.GetVendorBuyRate(),Session.GetVendorSellRate());
        }
        if(NextStock==INDEX_NONE)return;
        const auto& Stock=Session.GetVendorMerchandise();
        while(NextStock<Stock.Num()&&Pending.Len()<24000)
        {
            const auto& Item=Stock[NextStock++];
            const int32 Class=ClassOf(Item);
            FHeaderValues Meta;
            HeaderFields(Item,Meta);
            AppendObjectRecord(Item,Class,Meta,Item.Position,true);
        }
        if(NextStock==Stock.Num())
        {
            Pending+=TEXT("ENDVENDOR\n");
            NextStock=INDEX_NONE;
        }
    }

    static FACEPosition CreaturePose(const FACEWorldObject& O,const UACEWorldPresenterComponent* Presenter)
    {
        auto P=O.Position;
        if(Presenter&&P.IsValid()&&!O.ContainerId&&!O.WielderId&&(O.bIsPlayer||(O.ItemType&ACEItemType::Creature)))
            if(const auto* Actor=Presenter->FindEntityActor(O.Guid);Actor&&Actor->GetLastAceCellId()==P.CellId)
                P.SetLocationFromUnreal(Actor->GetActorLocation());
        return P;
    }

    void AppendRotation(const FACEPosition& P)
    {
        Pending+=FString::Printf(TEXT("\t%.9g\t%.9g\t%.9g\t%.9g"),P.RotationW,P.RotationXYZ.X,P.RotationXYZ.Y,P.RotationXYZ.Z);
    }

    void UpdatePose(int32 Guid,const FACEPosition& P)
    {
        auto* Old=SentPositions.Find(Guid);
        if(!Old)return;
        if(Old->CellId==P.CellId && Old->Location.Equals(P.Location,.001) &&
           (!WantsOrientation || (Old->RotationW==P.RotationW && Old->RotationXYZ.Equals(P.RotationXYZ,.000001))))return;
        const auto Coords=ACEWaypoint::Coordinates(P);
        Pending+=FString::Printf(TEXT("POSITION\t%d\t%d\t%.6f\t%.6f\t%.4f\t%.4f\t%.4f"),
            Guid,P.CellId,Coords.Y,Coords.X,P.Location.X,P.Location.Y,P.Location.Z);
        if(WantsOrientation && P.IsValid())AppendRotation(P);
        Pending+=TEXT("\n");
        *Old=P;
    }

    void SyncObject(const FACEWorldObject& O,const FACEPosition& P,const UACEPluginSubsystem& Plugins)
    {
        const int32 Class=ClassOf(O);
        FHeaderValues Meta;
        HeaderFields(O,Meta);
        uint32 Hash=FCrc::MemCrc32(Meta,sizeof(Meta),GetTypeHash(O.Name));
        Hash=HashCombineFast(Hash,GetTypeHash(Class));
        Hash=HashCombineFast(Hash,HashCombineFast(GetTypeHash(O.SetupId),GetTypeHash(O.GetValidObjectScale())));
        Hash=HashCombineFast(Hash,GetTypeHash(P.IsValid()));
        Hash=HashCombineFast(Hash,HashCombineFast(O.ItemCurrentMana,O.ItemMaximumMana));
        if(O.CreateFlags1&1)Hash=HashCombineFast(Hash,GetTypeHash(O.PluralName));
        if(O.CreateFlags1&0x20)Hash=HashCombineFast(Hash,GetTypeHash(O.UseRadius));
        if(O.CreateFlags1&0x1000000)Hash=HashCombineFast(Hash,GetTypeHash(O.SalvageWorkmanship));
        if(O.CreateFlags2&4)Hash=HashCombineFast(Hash,GetTypeHash(O.CooldownDuration));
        if(O.CreateFlags2&8)Hash=HashCombineFast(Hash,GetTypeHash(O.PetOwnerId));
        Hash=HashCombineFast(Hash,HashCombineFast(O.CreateFlags1,HashCombineFast(O.PhysicsDataFlags,O.ObjectDescriptionFlags)));
        Hash=HashCombineFast(Hash,FCrc::MemCrc32(O.Appearance.DecalModelData.GetData(),O.Appearance.DecalModelData.Num()));

        const FSentObject* Prev=Sent.Find(O.Guid);
        const bool IsNew=!Prev;
        if(Prev && Prev->HeaderHash==Hash)
        {
            if(Prev->PhysicsState!=O.PhysicsState)OnPhysicsState(O.Guid,O.PhysicsState);
            UpdatePose(O.Guid,P);
            return;
        }
        Sent.Add(O.Guid,FSentObject{Hash,O.PhysicsState});
        SentPositions.Add(O.Guid,P);
        Meta[3]=P.CellId;
        // CPhysicsObj::GetHeight delegates to CPartArray, which uses the
        // authored setup height times Z scale. Resolve only on header changes.
        float Height=0.f;
        if(O.SetupId && !O.ContainerId && !O.WielderId && P.IsValid())
            if(auto* GI=Plugins.GetGameInstance())
                if(auto* Dat=GI->GetSubsystem<UACEDatSubsystem>())
                {
                    float Step,BaseHeight,Radius;uint32 Anim;
                    if(Dat->TryGetSetupPhysics(O.SetupId,Step,BaseHeight,Radius,Anim))
                        Height=BaseHeight*O.GetValidObjectScale();
                }
        AppendObjectRecord(O,Class,Meta,P,false,Height);
        if(IsNew)
            if(const auto* Info=Plugins.GetPluginAppraisals().Find(O.Guid))Appraisal(*Info,&O);
    }

    void OnObjectCreated(const FACEWorldObject& Object,const UACEPluginSubsystem* Plugins)
    {
        const bool LootItem=ReportedGroundContainer && Object.ContainerId==ReportedGroundContainer;
        if(!Player || Entering || !(LootItem || Object.IsCorpse() || Object.IsDoor()))return;
        if(LootItem && !WireQueue.IsEmpty())
        {
            auto& Record=WireQueue.Last();
            FACEBinaryReader Message(Record.Bytes);
            if(Record.Inbound && Message.CanRead(8) && Message.ReadUInt32()==ACEOpcode::ObjectCreate &&
                Message.ReadInt32()==Object.Guid)
            {
                // ViewContents and the drops can arrive in one tick. Publishing the
                // drop before that older message lets vTank evaluate it before its
                // own CreateObject handler has constructed a valid GameItemInfo.
                Swap(Pending,Record.BeforeDispatch);
                SyncObject(Object,Object.Position,*Plugins);
                Swap(Pending,Record.BeforeDispatch);
                return;
            }
        }
        SyncObject(Object,Object.Position,*Plugins);
    }

    void OnAppraisal(const FACEAppraisalInfo& Info,const UACEClientSubsystem* Client)
    {
        // The original looter evaluates a rule inside the Identify response callback.
        // Its WorldFilter lookup must already contain the properties from that response.
        if(Player && Sent.Contains(Info.ObjectGuid))
            if(auto Session=CastingSession.Pin())
                Appraisal(Info,Session->GetWorldObjects().Find(Info.ObjectGuid));
        // Cached ID data is also sent on object creation. Only a server reply for
        // the player's current inspection completes the SDK's user-ID hook.
        if(Player && !Entering && WantsIdCompletion)
        {
            const bool Manual=Client->GetIdentifyRequestGuid()==Info.ObjectGuid && Client->GetIdentifyRequestSerial()!=LastManualIdentifySerial;
            if(Manual)LastManualIdentifySerial=Client->GetIdentifyRequestSerial();
            Pending+=FString::Printf(TEXT("IDCOMPLETE\t%d\t%d\n"),Info.ObjectGuid,Manual?1:0);
        }
    }

    void SendContents(const FACESession& Session,int32 Guid,const UACEPluginSubsystem& Plugins)
    {
        const auto* Contents=Session.GetContainerContents(Guid);
        if(!Contents)return;
        const bool Ground=Guid==Session.GetOpenExternalContainerGuid();
        if(Ground)
        {
            // Looters enumerate WorldFilter during ViewContents, then look up later
            // arrivals inside CreateObject. Both callbacks can precede the next poll.
            const auto& World=Session.GetWorldObjects();
            const auto* Container=World.Find(Guid);
            if(!Container)return;
#if !UE_BUILD_SHIPPING
            if(TraceHunt&&Command==TEXT("vt"))
                UE_LOG(LogTemp,Display,TEXT("Decal hunt opened %s %08X with %d items"),*Container->Name,Guid,Contents->Num());
#endif
            SyncObject(*Container,Container->Position,Plugins);
            for(const auto& Ref:*Contents)
                if(const auto* Item=World.Find(Ref.ItemGuid);Item && Item->ContainerId==Guid)
                    SyncObject(*Item,Item->Position,Plugins);
            ReportedGroundContainer=Guid;
        }
        Pending+=FString::Printf(TEXT("%s\t%d"),Ground?TEXT("LOOTOPEN"):TEXT("PACKLIST"),Guid);
        for(const auto& Ref:*Contents)Pending+=FString::Printf(TEXT("\t%d:%d"),Ref.ItemGuid,Ref.ContainerType);
        Pending+=TEXT("\n");
    }

    void OnContents(int32 Guid,const UACEPluginSubsystem* Plugins)
    {
        if(Player&&!Entering&&Guid!=Player)
            if(auto Session=CastingSession.Pin())SendContents(*Session,Guid,*Plugins);
    }

    void OnGroundClosed(int32 Guid)
    {
        if(Guid&&Guid==ReportedGroundContainer)
        {
            Pending+=FString::Printf(TEXT("LOOTCLOSE\t%d\n"),Guid);
            ReportedGroundContainer=0;
        }
    }

    void Objects(UACEClientSubsystem& C,const UACEPluginSubsystem& Plugins,const FACEPosition& PlayerPose)
    {
        const auto Session=C.GetSession();
        if(!Session)return;
        const auto* Mode=C.GetWorld()?C.GetWorld()->GetAuthGameMode():nullptr;
        const auto* Presenter=Mode?Mode->FindComponentByClass<UACEWorldPresenterComponent>():nullptr;
        const auto& ObjectsMap=Session->GetWorldObjects();
        for(auto It=Sent.CreateIterator();It && Pending.Len()<32000;++It)
        {
            if(ObjectsMap.Contains(It.Key()))continue;
            Pending+=FString::Printf(TEXT("REMOVE\t%d\n"),It.Key());
            SentPositions.Remove(It.Key());
            for(auto Marker=Markers.CreateIterator();Marker;++Marker)
                if(Marker.Value().Id==It.Key())Marker.RemoveCurrent();
            It.RemoveCurrent();
        }
        for(const auto& Pair:ObjectsMap)
        {
            if(Pending.Len()>=32000)return;
            const auto& O=Pair.Value;
            const auto P=O.Guid==Player?PlayerPose:CreaturePose(O,Presenter);
            SyncObject(O,P,Plugins);
        }
        if(Entering)
        {
            SendContents(*Session,Player,Plugins);
            for(const auto& Pack:C.GetPlayerPacks())SendContents(*Session,Pack.Guid,Plugins);
        }
        const int32 Open=Session->GetOpenExternalContainerGuid();
        if(Open!=ReportedGroundContainer)
        {
            OnGroundClosed(ReportedGroundContainer);
            if(Open)SendContents(*Session,Open,Plugins);
        }
        if(Entering)
        {
            Pending+=TEXT("ENTER\n");
            if(WantsWire)
            {
                Pending+=ACEDecalData::Fellowship(*Session);
                Pending+=TEXT("WIREON\n");
            }
            Entering=false;
        }
    }

#if !UE_BUILD_SHIPPING
    const bool TraceHunt=FParse::Param(FCommandLine::Get(),TEXT("DecalHuntTrace"));
    void LogHuntPosition(UACEClientSubsystem& Client,const FACEPosition& Pose) const
    {
        const FVector Feet=Pose.ToUnrealLocation();
        const FACEWorldObject* Nearest=nullptr;
        FVector Offset=FVector::ZeroVector;
        double Range=DBL_MAX;
        for(const auto& Entry:SentPositions)
        {
            const auto* O=Client.FindWorldObject(Entry.Key);
            if(!O||O->bIsPlayer||O->bDying||!O->IsAttackable()||!(O->ItemType&ACEItemType::Creature)||!Entry.Value.IsValid())continue;
            const FVector Delta=(Entry.Value.ToUnrealLocation()-Feet)*.01;
            if(Delta.SizeSquared()<Range){Range=Delta.SizeSquared();Offset=Delta;Nearest=O;}
        }
        if(Nearest)UE_LOG(LogTemp,Display,TEXT("Decal hunt: player=(%.2f,%.2f,%.2f) heading=%.1f nearest=%s %08X deltaUE=(%.2f,%.2f,%.2f)m range=%.2fm selected=%08X keys=%d"),
            Feet.X*.01,Feet.Y*.01,Feet.Z*.01,Pose.GetAceHeadingDegrees(),*Nearest->Name,Nearest->Guid,Offset.X,Offset.Y,Offset.Z,FMath::Sqrt(Range),Client.GetSelectedObject().Guid,MovementKeys);
    }
#endif

    void Update(UACEClientSubsystem& C,const UACEPluginSubsystem& Plugins)
    {
        if(!Player||!WorldEvents||Pending.Len()>=32000)return;
        const bool Tank=Command==TEXT("vt");
        if(CastingSession.Pin()!=C.GetSession())
        {
            Detach();
            if(auto Session=C.GetSession())
            {
                CastingSession=Session;
                if(WantsWire)
                {
                    WireHandle=Session->OnWorldMessage.AddRaw(this,&FACEDecalHost::QueueWire);
                    const auto& AllegianceMessage=Session->GetLastAllegianceMessage();
                    if(!AllegianceMessage.IsEmpty())QueueWire(true,AllegianceMessage);
                }
                DeathHandle=Session->OnPlayerDeath.AddRaw(this,&FACEDecalHost::OnPlayerDeath);
                HealthHandle=Session->OnObjectHealth.AddRaw(this,&FACEDecalHost::OnHealth);
                PhysicsStateHandle=Session->OnPhysicsStateUpdate.AddRaw(this,&FACEDecalHost::OnPhysicsState);
                StringHandle=Session->OnObjectStringQuality.AddRaw(this,&FACEDecalHost::OnObjectString);
                SpellHandle=Session->OnSpellCastRequested.AddRaw(this,&FACEDecalHost::OnCast);
                ContentsHandle=Session->OnContainerContentsReceived.AddRaw(this,&FACEDecalHost::OnContents,&Plugins);
                CreateHandle=Session->OnObjectCreated.AddRaw(this,&FACEDecalHost::OnObjectCreated,&Plugins);
                LastManualIdentifySerial=C.GetIdentifyRequestSerial();
                AppraisalHandle=Session->OnAppraisal.AddRaw(this,&FACEDecalHost::OnAppraisal,static_cast<const UACEClientSubsystem*>(&C));
                CloseHandle=Session->OnCloseGroundContainer.AddRaw(this,&FACEDecalHost::OnGroundClosed);
            }
        }
        if(!Entering&&InPortal!=C.IsInPortalSpace())
        {
            InPortal=!InPortal;
            if(InPortal){MovementKeys=0;MovementOverridden=false;MovementUntil=0;}
            Pending+=InPortal?TEXT("PORTAL\t1\n"):TEXT("PORTAL\t0\n");
        }
        const auto& V=C.GetPlayerVitalsView();
        auto P=C.GetPlayerPosition();
        auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
        if(PC)PC->TryGetLocallyPredictedPosition(P);
        const auto& L=P.Location;
        // GoArrow's indoor/outdoor test reads the current EnvCell's flags
        // synchronously. Deliver it ahead of the matching position.
        if(!Tank&&LastCell!=P.CellId)
        {
            LastCell=P.CellId;
            auto* Dat=C.GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
            TArray<uint8> Cell;
            if((P.CellId&0xffff)>=0x100 && Dat && Dat->IsCellReady() && Dat->CellDat->ReadFile(uint32(P.CellId),Cell) && Cell.Num()<=16384)
                Pending+=FString::Printf(TEXT("CELL\t%d\t%s\n"),P.CellId,*FBase64::Encode(Cell));
        }
        FString State=FString::Printf(TEXT("STATE\t%d\t%.4f\t%.4f\t%.4f\t%.3f\t%d\t%d\t%d"),P.CellId,L.X,L.Y,L.Z,
            P.GetAceHeadingDegrees(),C.GetSelectedObject().Guid,V.CombatMode,V.Level);
        const int32 Stats[]={V.MaxHealth,V.Health,V.MaxStamina,V.Stamina,V.MaxMana,V.Mana,V.BaseMaxHealth,V.BaseMaxStamina,V.BaseMaxMana,
            V.GetBuffedStrength(),V.GetBuffedEndurance(),V.GetBuffedQuickness(),V.GetBuffedCoordination(),V.GetBuffedFocus(),V.GetBuffedSelf(),
            V.Strength,V.Endurance,V.Quickness,V.Coordination,V.Focus,V.Self};
        for(int32 Stat:Stats)State+=TEXT("\t")+FString::FromInt(Stat);
        State+=FString::Printf(TEXT("\t%lld\t%d\t%lld"),V.TotalExperience,C.GetOpenExternalContainerGuid(),V.AvailableLuminance);
        const auto Busy=C.GetSession()->GetInventoryBusyState();
        State+=FString::Printf(TEXT("\t%d\t%d\t%d\t%d"),C.GetOpenVendorGuid(),Busy.Key,Busy.Value,V.AgeSeconds);
        const int32* BaseRank=V.StatQualityInts.Find(30);
        const int32 Rank=V.EffectiveAllegianceRank>=0?V.EffectiveAllegianceRank:
            BaseRank&&*BaseRank>=0?*BaseRank:C.GetSession()->GetAllegiance().Rank;
        const auto* Binder=PC?PC->GetActionDeckBinder():nullptr;
        State+=FString::Printf(TEXT("\t%d\t%u\t%d"),Rank,C.GetCharacterOptions1(),Binder&&Binder->IsChatTextEntryFocused()?1:0);
        int64 XpToNext=0;
        if(auto* Dat=C.GetGameInstance()->GetSubsystem<UACEDatSubsystem>())Dat->TryGetXpToNextLevel(V.TotalExperience,V.Level,XpToNext);
        State+=FString::Printf(TEXT("\t%lld\t%u"),XpToNext,C.GetSession()->GetCharacterOptions2());
        if(LastState!=State){LastState=State;Pending+=State+TEXT("\n");}
        const double Now=FPlatformTime::Seconds();
        if(Now>=NextSkills)
        {
#if !UE_BUILD_SHIPPING
            if(Tank&&TraceHunt)LogHuntPosition(C,P);
#endif
            const bool FirstCharacterSnapshot=NextSkills==0;
            NextSkills=Now+1;
            FShortcuts Shortcuts;
            for(int32 Slot=0;Slot<FACESession::NumItemShortcuts;++Slot)Shortcuts.Add(C.GetShortcutObject(Slot));
            if(FirstCharacterSnapshot||LastShortcuts!=Shortcuts)
            {
                Pending+=TEXT("SHORTCUTS");
                for(int32 Id:Shortcuts)Pending+=TEXT("\t")+FString::FromInt(Id);
                Pending+=TEXT("\n");
                LastShortcuts=Shortcuts;
            }
            FString Skills=TEXT("CHARCLASS\t")+FBase64::Encode(V.TemplateName)+TEXT("\n");
            int32 Burden=0;C.TryGetPlayerEncumbrance(Burden);
            const int32 Capacity=FMath::Max(1,(150+FMath::Clamp(30*V.CarryingCapacityAugs,0,150))*V.GetBuffedStrength());
            float Vitae=1.f;C.TryGetVitaeMultiplier(Vitae);
            static const TCHAR* Races[]={TEXT(""),TEXT("Aluvian"),TEXT("Gharu'ndim"),TEXT("Sho"),TEXT("Viamontian"),TEXT("Umbraen"),TEXT("Gearknight"),TEXT("Tumerok"),TEXT("Lugian"),TEXT("Empyrean"),TEXT("Penumbraen"),TEXT("Undead"),TEXT("Olthoi"),TEXT("Olthoi")};
            FString Race=V.QualityStrings.FindRef(4),Gender=V.QualityStrings.FindRef(3);
            if(Race.IsEmpty()&&V.HeritageGroup>=0&&V.HeritageGroup<UE_ARRAY_COUNT(Races))Race=Races[V.HeritageGroup];
            if(Gender.IsEmpty())Gender=V.Gender==1?TEXT("Male"):V.Gender==2?TEXT("Female"):TEXT("");
            Skills+=FString::Printf(TEXT("POPULATION\t%d\n"),C.GetSession()->GetServerPopulation());
            const auto& Allegiance=C.GetSession()->GetAllegiance();
            const uint64 AllegianceRevision=C.GetSession()->GetAllegianceProfileRevision();
            if(FirstCharacterSnapshot||LastAllegianceRevision!=AllegianceRevision)
            {
                Pending+=FString::Printf(TEXT("ALLEGIANCE\t%d"),Allegiance.TotalMembers);
                auto Member=[this](TCHAR Role,const FACEAllegianceMember& M)
                {
                    if(M.Guid)Pending+=FString::Printf(TEXT("\t%c:%d:%d:%d:%d:%s"),Role,M.Guid,M.HeritageGroup,M.Gender,M.Rank,*FBase64::Encode(M.Name));
                };
                Member('M',Allegiance.Monarch);Member('P',Allegiance.Patron);
                for(const auto& Vassal:Allegiance.Vassals)Member('V',Vassal);
                Pending+=TEXT("\n");
                LastAllegianceRevision=AllegianceRevision;
            }
            Skills+=FString::Printf(TEXT("CHARINFO\t%u\t%d\t%d\t%d\t%d\t%s\t%s\t%d\t%lld\t%d"),
                uint32(V.StatQualityInts.FindRef(98)),int32(100LL*Burden/Capacity),Burden,V.NumDeaths,Allegiance.bValid?Allegiance.TotalVassals:V.StatQualityInts.FindRef(35),
                *FBase64::Encode(Gender),*FBase64::Encode(Race),V.AvailableSkillCredits,V.AvailableExperience,FMath::RoundToInt(100*(1-Vitae)));
            // Decal's AugmentationArray contains the property IDs that are owned.
            for(int32 Id:{218,219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,240,241,242,243,244,245,246,294,295,296,297,298,299,300,301,302,309,310,326,328,329,330,331,332,333,334,335,336,337,338,339,340,341,342,343,344,365})
                if(V.StatQualityInts.FindRef(Id)>0)Skills+=TEXT("\t")+FString::FromInt(Id);
            Skills+=TEXT("\n");
            const int32 Starts[]={V.StrengthStart,V.EnduranceStart,V.QuicknessStart,V.CoordinationStart,V.FocusStart,V.SelfStart};
            for(int32 Id=1;Id<=6;++Id)
                Skills+=FString::Printf(TEXT("ATTRIBUTE\t%d\t%d\t%d\t%d\t%d\t%d\n"),Id,V.GetAttributeBase(Id),Stats[8+Id],Starts[Id-1],V.GetAttributeXpSpent(Id),V.GetAttributeRanks(Id));
            Skills+=FString::Printf(TEXT("VITALDETAIL\t2\t%d\t%d\t%d\t%d\t%d\nVITALDETAIL\t4\t%d\t%d\t%d\t%d\t%d\nVITALDETAIL\t6\t%d\t%d\t%d\t%d\t%d\n"),
                V.BaseMaxHealth,V.Health,V.MaxHealth,V.HealthRanks,V.HealthXpSpent,V.BaseMaxStamina,V.Stamina,V.MaxStamina,V.StaminaRanks,V.StaminaXpSpent,V.BaseMaxMana,V.Mana,V.MaxMana,V.ManaRanks,V.ManaXpSpent);
            for(const auto& S:V.Skills)
                Skills+=FString::Printf(TEXT("SKILL\t%d\t%d\t%d\t%d\t%s\t%d\t%d\t%d\n"),S.SkillId,S.AdvancementClass,S.Current,S.GetDisplayBase(),*FBase64::Encode(S.Name),S.Ranks,S.XpSpent,S.InitLevel);
            if(Skills!=LastSkills){Pending+=Skills;LastSkills=MoveTemp(Skills);}
            const auto& Book=C.GetSession()->GetKnownSpells();
            if(FirstCharacterSnapshot||LastSpellbook!=Book)
            {
                Pending+=TEXT("BOOK");
                for(int32 Id:Book)Pending+=TEXT("\t")+FString::FromInt(Id);
                Pending+=TEXT("\n");
                LastSpellbook=Book;
            }
            FString Auras;
            for(const auto& E:C.GetActiveEnchantments())
                Auras+=FString::Printf(TEXT("\t%d:%d:%d:%d:%.9g:%.9g:%.6f:%d:%d:%d:%.9g"),E.SpellId,E.Layer,E.SpellCategory,E.PowerLevel,
                    E.Duration,E.StartTime,E.ReceivedAt,E.CasterGuid,E.StatModType,E.StatModKey,E.StatModValue);
            if(FirstCharacterSnapshot||Auras!=LastAuras)
            {
                Pending+=FString::Printf(TEXT("AURAS\t%.6f%s\n"),Now,*Auras);
                LastAuras=MoveTemp(Auras);
            }
        }
        if(Entering||Now>=NextObjects)
        {
            NextObjects=Now+.25;
            Objects(C,Plugins,P);
        }
        else if(Tank)
        {
            UpdatePose(Player,P);
            const auto* Target=C.FindWorldObject(C.GetSelectedObject().Guid);
            if(Target&&Target->Guid!=Player&&(Target->ItemType&ACEItemType::Creature))
            {
                const auto* Mode=C.GetWorld()?C.GetWorld()->GetAuthGameMode():nullptr;
                UpdatePose(Target->Guid,CreaturePose(*Target,Mode?Mode->FindComponentByClass<UACEWorldPresenterComponent>():nullptr));
            }
        }
        if(!Entering&&C.GetSession())VendorStock(*C.GetSession());
    }

    void Geometry(UACEClientSubsystem& Client,const UACEPluginSubsystem& Plugins,const FString& Line)
    {
        if(!Ready||Entering||Command!=TEXT("vt")||!Player||
            Client.GetSessionState()!=EACESessionState::InWorld||Client.IsInPortalSpace()||
            Client.GetPlayerGuid()!=Player||Client.GetServerName()!=Server)return;
        TArray<FString> F;
        Line.ParseIntoArray(F,TEXT("\t"),false);
        int32 Who,Serial,Kind,Target,Height;
        float Radius,Step;
        if(F.Num()!=8||!LexTryParseString(Who,*F[1])||Who!=Player||
            !LexTryParseString(Serial,*F[2])||!LexTryParseString(Kind,*F[3])||Kind<0||Kind>5||
            !LexTryParseString(Target,*F[4])||!LexTryParseString(Height,*F[5])||
            !LexTryParseString(Radius,*F[6])||!FMath::IsFinite(Radius)||
            !LexTryParseString(Step,*F[7])||!FMath::IsFinite(Step))return;
        if(Kind&&(Height<1||Height>3||Radius<0||Radius>5||Step<=0))return;
        const bool Clear=Plugins.CheckDecalGeometry(Kind,Target,Height,Radius,FMath::Clamp(Step,.1f,10.f));
        Pending+=FString::Printf(TEXT("GEOMETRY\t%d\t%d\n"),Serial,Clear?1:0);
    }

    bool Attacking=false;
    TOptional<float> RequestedHeading;
    int32 MovementKeys=0;
    TOptional<float> MovementBearing;
    bool MovementOverridden=false;
    double MovementUntil=0;

    bool ApplyMovementKeys(bool Manual,float& Forward,float& Turn,bool& Running,bool Blocked=false,float* Strafe=nullptr)
    {
        if(!(MovementKeys & ~4))return false;
        if(Manual)MovementOverridden=true;
        if(Blocked||MovementOverridden||FPlatformTime::Seconds()>=MovementUntil)return false;
        if(MovementKeys&(3|128))
        {
            Forward=float((MovementKeys&3)!=0)-float((MovementKeys&128)!=0);
            Running=(MovementKeys&4)==0;
        }
        if(Strafe && (MovementKeys&96))
        {
            *Strafe=float((MovementKeys&64)!=0)-float((MovementKeys&32)!=0);
            Running=(MovementKeys&4)==0;
        }
        if(MovementKeys&24)
            Turn=float((MovementKeys&16)!=0)-float((MovementKeys&8)!=0);
        return true;
    }
    TArray<int32> PendingAppraisals;
    double NextAppraisalBatch=0;
    void FlushAppraisals(double Now,TFunctionRef<void(int32)> Request)
    {
        if(PendingAppraisals.IsEmpty()||Now<NextAppraisalBatch)return;
        const int32 Count=FMath::Min(12,PendingAppraisals.Num());
        for(int32 I=0;I<Count;++I)Request(PendingAppraisals[I]);
        PendingAppraisals.RemoveAt(0,Count,EAllowShrinking::No);
        NextAppraisalBatch=Now+1.;
    }
    void Action(UACEClientSubsystem& C,const FString& Line)
    {
        if(!Ready||Entering||!Player||C.IsInPortalSpace()||C.GetSessionState()!=EACESessionState::InWorld||C.GetPlayerGuid()!=Player||C.GetServerName()!=Server)return;
        TArray<FString> Fields;
        Line.ParseIntoArray(Fields,TEXT("\t"),false);
        int32 Who,Id,Target;
        if((Fields.Num()!=5&&Fields.Num()!=6&&Fields.Num()!=7)||!LexTryParseString(Who,*Fields[1])||Who!=Player||
            !LexTryParseString(Id,*Fields[3])||!LexTryParseString(Target,*Fields[4]))return;
        const double Now=FPlatformTime::Seconds();
        if(Now>=ActionWindow){Actions=HealthQueries=0;ActionWindow=Now+1;}
        const FString& Op=Fields[2];
        if(Command==TEXT("vwt") && Op==TEXT("WINDOWRECT") && Fields.Num()==7)
        {
            int32 Y=0,W=0,H=0;
            FString Width,Height;
            if(!LexTryParseString(Y,*Fields[5]) || !Fields[6].Split(TEXT(","),&Width,&Height) ||
                !LexTryParseString(W,*Width) || !LexTryParseString(H,*Height) ||
                Target < -32768 || Target>32767 || Y < -32768 || Y>32767 || W<=0 || W>32768 || H<=0 || H>32768)return;
            auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
            if(auto* UI=PC?PC->GetActionDeckBinder():nullptr)
                for(const auto& Window:ACERetailUILayout::Windows)
                    if(Window.DecalId==Id)
                    {
                        UI->SetDecalRegion(Window.Tag,FIntRect(Target,Y,Target+W,Y+H));
                        MagRegions.Remove(Id);
                        break;
                    }
            return;
        }
#if !UE_BUILD_SHIPPING
        if(TraceHunt&&Command==TEXT("vt")&&(Op==TEXT("ATTACK")||Op==TEXT("SELECT")||Op==TEXT("CAST")||(Op==TEXT("LOCOMOTION")&&MovementKeys!=Id)))
            UE_LOG(LogTemp,Display,TEXT("Decal hunt action: %s"),*Line);
#endif
        if(Command==TEXT("vt")&&Op==TEXT("LOCOMOTION")&&(Fields.Num()==5||Fields.Num()==6)&&Id>=0&&Id<=255)
        {
            // Key-up cannot wait behind appraisal or cast traffic.
            int32 MilliDegrees=0;
            if(Fields.Num()==6&&(!LexTryParseString(MilliDegrees,*Fields[5])||MilliDegrees<0||MilliDegrees>=360000))return;
            MovementBearing.Reset();
            if(Fields.Num()==6&&(Id&24))MovementBearing=MilliDegrees/1000.f;
            MovementKeys=Id;
            if(!(Id & ~4))MovementOverridden=false;
            MovementUntil=Now+1.;
            return;
        }
        // An initial scan can request many item IDs while the macro is equipping or casting.
        if(Op==TEXT("ID"))
        {
            if(Fields.Num()==5&&C.FindWorldObject(Id))PendingAppraisals.AddUnique(Id);
            return;
        }
        if(Command==TEXT("vt")&&Op==TEXT("QUERYHEALTH")&&Fields.Num()==5)
        {
            if(HealthQueries<12&&C.GetSession()->CanQueryObjectHealth(Id))
            {
                ++HealthQueries;
                C.GetSession()->SendGameActionU32(ACEGameAction::QueryHealth,uint32(Id));
            }
            return;
        }
        if(Op==TEXT("FACE")&&Fields.Num()==5&&FMath::Abs(int64(Id))<=360000)
        {
            const auto Dir=FACEPosition::UnrealDirFromAceHeadingDegrees(Id/1000.f);
            RequestedHeading=FACEPosition::QuatFromUnrealTravelDir2D(Dir).Rotator().Yaw;
            return;
        }
        if(Op==TEXT("ENDATTACK")&&Attacking){C.GetSession()->SendCancelAttack();Attacking=false;return;}
        // Waiting for an inventory receipt blocks more transfers. Opening a door
        // or the next corpse is a world use, with its own UseDone acknowledgement.
        const FACEWorldObject* UseObject=Op==TEXT("USE")?C.FindWorldObject(Id):nullptr;
        if(Op==TEXT("USE") && Target && (Target!=Id || Target!=C.GetOpenExternalContainerGuid()))return;
        // Using a Ust and staging items are local UI operations. A single plugin
        // tick can fill the entire list before requesting one server transaction.
        const bool OpenSalvage=UseObject && !Target &&
            ACEInventoryRules::DetermineOwnedUse(*UseObject,Player)==EACEOwnedItemUse::Salvage &&
            C.IsOwnedInventoryItem(*UseObject);
        if(Fields.Num()==5 && Target==0 && (OpenSalvage || Op==TEXT("SALVAGEADD") || (Op==TEXT("SALVAGE") && !Id)))
        {
            auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
            if(auto* UI=PC?PC->GetActionDeckBinder():nullptr)
            {
                if(OpenSalvage)UI->ShowSalvagePanel(Id);
                else if(Op==TEXT("SALVAGEADD"))UI->AddItemToSalvageQueue(Id);
                else if(Actions<12){++Actions;UI->SubmitSalvageQueue();}
            }
            return;
        }
        const bool OpeningWorldObject=UseObject&&UseObject->bHasPosition&&!UseObject->ContainerId&&
            !UseObject->WielderId&&!UseObject->ParentGuid&&
            (UseObject->IsDoor()||(UseObject->IsCorpse()&&!C.GetOpenExternalContainerGuid()));
        if(Command==TEXT("vt")&&(Op==TEXT("PACK")||Op==TEXT("MOVE")||Op==TEXT("USE")||Op==TEXT("APPLY")||
            Op==TEXT("ACTIVATE")||Op==TEXT("WIELDHAND"))&&
            (C.IsUseBusy()||(!OpeningWorldObject&&C.GetSession()->GetInventoryBusyState().Key!=0)))return;
        if(Actions>=12)return;
        ++Actions;
        if(Op==TEXT("RAISEATTR") || Op==TEXT("RAISEVITAL") || Op==TEXT("RAISESKILL"))
        {
            const auto& Vitals=C.GetSession()->GetPlayerVitals();
            if(Fields.Num()!=5 || Target<=0 || Target>Vitals.AvailableExperience || C.GetSession()->IsLogOffPending())return;
            auto* Dat=C.GetGameInstance()->GetSubsystem<UACEDatSubsystem>();
            if(!Dat)return;
            int64 NextRank=0,MaxSpend=0;
            if(Op==TEXT("RAISESKILL"))
            {
                const auto* Skill=Vitals.Skills.FindByPredicate([Id](const auto& S){return S.SkillId==Id;});
                if(!Skill || Skill->AdvancementClass<2)return;
                Dat->TryGetSkillXpToNextRank(Skill->AdvancementClass,Skill->XpSpent,NextRank,&MaxSpend,1);
                if(NextRank>0 && Target<=MaxSpend)C.SendRaiseSkill(Id,Target);
                return;
            }
            const bool Attribute=Op==TEXT("RAISEATTR");
            if(Attribute ? (Id<1 || Id>6) : (Id!=1 && Id!=3 && Id!=5))return;
            Dat->TryGetStatRaiseCost(Vitals,Attribute?Id:0,Attribute?0:Id,NextRank,&MaxSpend);
            if(NextRank<=0 || Target>MaxSpend)return;
            if(Attribute)C.SendRaiseAttribute(Id,Target);
            else C.SendRaiseVital(Id,Target);
            return;
        }
        if(Command==TEXT("mt")&&Op==TEXT("FELLOWCREATE")&&Id==0&&Target==0&&Fields.Num()==6)
        {
            FString Name;
            if(Fields[5].Len()>432||!FBase64::Decode(Fields[5],Name)||Name.IsEmpty()||Name.Len()>80)return;
            for(TCHAR Ch:Name)if(FChar::IsControl(Ch))return;
            C.SendFellowshipCreate(Name);return;
        }
        if((Command==TEXT("mt")||(Command==TEXT("tf")&&Op==TEXT("DIALOG")))&&Fields.Num()==5&&Target==0)
        {
            if(Op==TEXT("CLOSECLIENT")&&Id==0)
            {
                auto* GI=C.GetGameInstance();const auto* VP=GI->GetGameViewportClient();
                if(VP&&GI->GetWorld()&&GI->GetWorld()->WorldType==EWorldType::Game)
                    if(auto Window=VP->GetWindow())Window->RequestDestroyWindow();
                return;
            }
            if(Op==TEXT("DIALOG")||Op==TEXT("CHATSIZE"))
            {
                auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
                if(auto* UI=PC?PC->GetActionDeckBinder():nullptr)
                {
                    if(Op==TEXT("DIALOG"))UI->AnswerDecalDialog(Id);
                    else if(Id==0||Id==1)UI->SetDecalChatExpanded(Id!=0);
                }
                return;
            }
        }
        if(Fields.Num()==5)
        {
            if(Op==TEXT("LOGOUT")&&Id==0){C.Logout();return;}
            if(Op==TEXT("FELLOWOPEN")&&(Id==0||Id==1)){C.SendFellowshipChangeOpenness(Id!=0);return;}
            if(Op==TEXT("FELLOWQUIT")&&(Id==0||Id==1)){C.SendFellowshipQuit(Id!=0);return;}
            if(Op==TEXT("FELLOWRECRUIT")&&C.FindWorldObject(Id)){C.SendFellowshipRecruit(Id);return;}
            if(Op==TEXT("TRADEACCEPT")&&Id==0){C.SendAcceptTrade();return;}
            if(Op==TEXT("TRADEDECLINE")&&Id==0){C.SendDeclineTrade();return;}
            if(Op==TEXT("TRADERESET")&&Id==0){C.SendResetTrade();return;}
            if(Op==TEXT("TRADEEND")&&Id==0){C.SendCloseTrade();return;}
            if(Op==TEXT("DROP")||Op==TEXT("TRADEADD"))
            {
                const auto* Item=C.FindWorldObject(Id);
                if(Item&&C.IsOwnedInventoryItem(*Item))
                {if(Op==TEXT("DROP"))C.SendDropItem(Id);else C.SendAddToTrade(Id);}
                return;
            }
        }
        if(IsSelectorFilter()&&Op==TEXT("SAY")&&Fields.Num()==6&&Id==0&&Target==0)
        {
            FString Text;
            if(Fields[5].Len()>5500||!FBase64::Decode(Fields[5],Text)||Text.IsEmpty()||Text.Len()>1024||
                Text.StartsWith(TEXT("/"))||Text.StartsWith(TEXT("@")))return;
            for(TCHAR Ch:Text)if(FChar::IsControl(Ch))return;
            C.SendChatMessage(Text);return;
        }
        if((IsVirindiReporter||Command==TEXT("vt")||Command==TEXT("mt")||Command==TEXT("ch")||IsSelectorFilter())&&Op==TEXT("CHATCOMMAND")&&Fields.Num()==6&&Id==0&&Target==0)
        {
            FString Text;
            if(Fields[5].Len()>5500||!FBase64::Decode(Fields[5],Text)||Text.Len()>1024||
                (!Text.StartsWith(TEXT("/"))&&!Text.StartsWith(TEXT("@"))))return;
            if(IsVirindiReporter&&!Text.StartsWith(TEXT("/a "))&&!Text.StartsWith(TEXT("/f ")))return;
            for(TCHAR Ch:Text)if(FChar::IsControl(Ch))return;
            auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
            auto* Binder=PC?PC->GetActionDeckBinder():nullptr;
            if(!Binder||!Binder->DispatchActionDeckCommand(Text))
                C.ReceiveChatMessage(TEXT("[Decal] Could not run the meta chat command: ")+Text,FString(),ACEChatMessageType::System,ACEChatMessageType::Plugin);
            return;
        }
        if(Command==TEXT("vt")&&Op==TEXT("MANSIONRECALL")&&Fields.Num()==5&&Id==0&&Target==0)
        {
            C.SendTeleToMansion();
            return;
        }
        if(Command==TEXT("vt")&&Op==TEXT("ATTACK")&&Fields.Num()==6)
        {
            const auto* Object=C.FindWorldObject(Id);
            float Power=0;
            if(!Object||Id==Player||Object->bDying||!Object->IsAttackable()||C.GetSelectedObject().Guid!=Id||
                Target<1||Target>3||!LexTryParseString(Power,*Fields[5])||!FMath::IsFinite(Power))return;
            auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
            if(Power==-1)Power=PC&&PC->GetActionDeckBinder()?PC->GetActionDeckBinder()->GetCombatPowerOrAccuracy():0.5f;
            if(Power<0||Power>1)return;
            const int32 Mode=C.GetPlayerVitals().CombatMode;
            if(Mode==ACECombatMode::Melee)C.SendTargetedMeleeAttack(Id,Target,Power);
            else if(Mode==ACECombatMode::Missile)C.SendTargetedMissileAttack(Id,Target,Power);
            else return;
            Attacking=true;
            if(PC)PC->ShowPluginAttack(Id,Target,Power);
            return;
        }
        if(Op==TEXT("PACK"))
        {
            int32 Slot;
            if(Fields.Num()!=7||!LexTryParseString(Slot,*Fields[5])||Slot<0||Slot>255||
                (Fields[6]!=TEXT("0")&&Fields[6]!=TEXT("1")))return;
            const auto* Item=C.FindWorldObject(Id);
            const auto* Pack=C.FindWorldObject(Target);
            if(!Item||Id==Target||!Target||(!C.IsOwnedInventoryItem(*Item)&&Target!=Player&&(!Pack||!C.IsOwnedInventoryItem(*Pack))))return;
            if(Target!=Player&&Target!=C.GetOpenExternalContainerGuid()&&(!Pack||!Pack->ItemsCapacity||!C.IsOwnedInventoryItem(*Pack)))return;
            if((Item->ContainerId==Target&&Item->PlacementPosition==Slot)||
                (LastSortItem==Id&&LastSortContainer==Target&&LastSortSlot==Slot&&Now<NextSortRetry))return;
            LastSortItem=Id;LastSortContainer=Target;LastSortSlot=Slot;NextSortRetry=Now+.75;
            C.SendPutItemInContainer(Id,Target,Slot,Fields[6]==TEXT("1"));return;
        }
        if(Op==TEXT("BUY")||Op==TEXT("SELL")||Op==TEXT("MOVE")||Op==TEXT("GIVE"))
        {
            if((Op==TEXT("BUY")||Op==TEXT("SELL"))&&Fields.Num()==6)
            {
                if(!Id||Id!=C.GetOpenVendorGuid())return;
                TArray<FString> Rows;Fields[5].ParseIntoArray(Rows,TEXT(","),false);
                if(Rows.IsEmpty()||Rows.Num()>128)return;
                TArray<TPair<int32,int32>> Cart;
                TSet<int32> Seen;
                for(const auto& Row:Rows)
                {
                    FString Key,Count;int32 Object,Amount;
                    if(!Row.Split(TEXT(":"),&Key,&Count)||!LexTryParseString(Object,*Key)||!LexTryParseString(Amount,*Count)||
                        !Object||Amount<1||Seen.Contains(Object))return;
                    Cart.Emplace(Amount,Object);Seen.Add(Object);
                }
                auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController());
                if(PC&&PC->GetActionDeckBinder())PC->GetActionDeckBinder()->SubmitDecalVendorCart(Id,Cart,Op==TEXT("BUY"));
            }
            if(Fields.Num()!=5)return;
            const auto* Item=C.FindWorldObject(Id);
            if(!Item)return;
            if(Op==TEXT("MOVE")&&Id!=Target)
            {
                const auto* Pack=C.FindWorldObject(Target);
                if(Pack&&Pack->Guid!=Item->Guid&&Pack->WeenieClassId==Item->WeenieClassId&&Pack->MaxStackSize>1&&
                    Pack->StackSize<Pack->MaxStackSize&&C.IsOwnedInventoryItem(*Pack)&&C.IsOwnedInventoryItem(*Item))
                    C.SendStackableMerge(Id,Target,FMath::Min(FMath::Max(Item->StackSize,1),Pack->MaxStackSize-Pack->StackSize));
                else if(Target==Player||(Pack&&Pack->ItemsCapacity>0&&C.IsOwnedInventoryItem(*Pack))||
                    (Target!=0&&Target==C.GetOpenExternalContainerGuid()&&C.IsOwnedInventoryItem(*Item)))
                    C.SendPutItemInContainer(Id,Target,0);
                else if(Pack&&Pack->IsGiveOrCreatureTarget()&&!Pack->IsVendor()&&C.IsOwnedInventoryItem(*Item))
                    C.SendGiveObjectRequest(Target,Id);
            }
            else if(Op==TEXT("GIVE")&&C.IsOwnedInventoryItem(*Item)&&Target!=Player)
            {
                const auto* Recipient=C.FindWorldObject(Target);
                if(Recipient&&Recipient->IsGiveOrCreatureTarget()&&!Recipient->IsVendor())C.SendGiveObjectRequest(Target,Id);
            }
            return;
        }
        if(Fields.Num()!=5)return;
        if(Op==TEXT("MODE")&&(Id==1||Id==2||Id==4||Id==8))C.SendChangeCombatMode(Id);
        else if(Op==TEXT("CAST")&&C.GetKnownSpells().Contains(Id)&&(!Target||Target==Player||C.FindWorldObject(Target)))
        {
            if(Target)C.SelectObject(Target);
            C.SendCastSpell(Id);
        }
        else if(Op==TEXT("SELECT")&&(!Id||Id==Player||C.FindWorldObject(Id)))C.SelectObject(Id);
        else if(const auto* Item=UseObject?UseObject:C.FindWorldObject(Id))
        {
            if(C.IsUseBusy()||(!OpeningWorldObject&&C.GetSession()->IsInventoryTransferPending()))return;
            if(Op==TEXT("USE"))
            {
#if !UE_BUILD_SHIPPING
                if(TraceHunt&&Command==TEXT("vt"))
                    UE_LOG(LogTemp,Display,TEXT("Decal hunt use %s %08X container=%08X requestedClose=%08X open=%08X"),
                        *Item->Name,Id,Item->ContainerId,Target,C.GetOpenExternalContainerGuid());
#endif
                if(Item->IsDirectDoorUseBlocked()){C.SendUseItem(Id);return;}
                const int32 Open=C.GetOpenExternalContainerGuid();
                if(Id==Open)
                {
                    // UseItem is a toggle in the plugin. Its queued request records
                    // the container the caller intended to close. An outstanding
                    // open can reach us after ViewContents has already arrived.
                    if(Target==Id)C.SendNoLongerViewingContents(Id);
                    return;
                }
                if(Open&&Item->ContainerId==Open&&!ACEInventoryRules::IsContainer(*Item))
                {
                    if(C.GetSession()->IsFullStackMergePending(Id))return;
                    const auto* Contents=C.GetSession()->GetContainerContents(Open);
                    if(Contents&&Contents->ContainsByPredicate([Id](const FACEContainerItemRef& Ref){return Ref.ItemGuid==Id;}))
                        C.SendInventoryPickup(Id,0);
                    return;
                }
                if(Item->WielderId==Player||C.IsOwnedInventoryItem(*Item))
                {
                    const auto Use=ACEInventoryRules::DetermineOwnedUse(*Item,Player);
                    if(Use==EACEOwnedItemUse::Backpack){C.SendPutItemInContainer(Id,Player,0);return;}
                    if(Use==EACEOwnedItemUse::WieldRight||Use==EACEOwnedItemUse::WieldLeft||Use==EACEOwnedItemUse::AutoWear)
                    {
                        const int64 Preferred=Use==EACEOwnedItemUse::WieldLeft?ACEEquipMask::Shield:0;
                        const int64 Slot=ACEEquipmentRules::ResolveWieldLocation(C,*Item,Preferred);
                        if(Slot)C.SendGetAndWieldItem(Id,Slot);
                        return;
                    }
                }
                if(Item->ShouldClientApproachForUse())
                {
                    if(auto* PC=Cast<AACEPlayerController>(C.GetGameInstance()->GetFirstLocalPlayerController()))
                        PC->BeginUseApproach(Id,Item->UseRadius);
                }
                else C.SendUseItem(Id);
            }
            else if(Op==TEXT("ACTIVATE"))
            {
                if(!ACEInventoryRules::IsUsable(Item->ItemUseable)||
                    (!Item->CurrentWieldedLocation&&ACEInventoryRules::LeastLimitedSourceUse(Item->ItemUseable)==4))return;
                if(!ACEItemUseable::IsTargeted(Item->ItemUseable)){C.SendUseItem(Id);return;}
                if(Target&&(Target==Player||C.FindWorldObject(Target)))C.SendUseWithTarget(Id,Target);
            }
            else if(Command==TEXT("vt")&&Op==TEXT("WIELDHAND")&&(Target==0||Target==1)&&
                (Item->ItemType&ACEItemType::MeleeWeapon)&&C.IsOwnedInventoryItem(*Item))
            {
                const int64 Preferred=Target==1?ACEEquipMask::Shield:ACEEquipMask::MeleeWeapon;
                if(Target==1&&!ACEEquipmentRules::CanWieldInSlot(*Item,Preferred))return;
                const int64 Slot=ACEEquipmentRules::ResolveWieldLocation(C,*Item,Preferred);
                if(Slot)C.SendGetAndWieldItem(Id,Slot);
            }
            else if(Op==TEXT("APPLY")&&C.FindWorldObject(Target))C.SendUseWithTarget(Id,Target);
        }
    }

    ~FACEDecalHost()
    {
        Detach();
        // Take ownership of both handles until an outstanding write finishes.
        // Closing stdin signals normal shutdown. A stuck plugin must not stall
        // the game thread or survive the session.
        if(Read)FPlatformProcess::ClosePipe(Read,nullptr);
        if(!Process.IsValid()){if(Write)FPlatformProcess::ClosePipe(nullptr,Write);return;}
        Async(EAsyncExecution::Thread,[Proc=Process,Pipe=Write,Task=MoveTemp(Writing)]()mutable
        {
            const double End=FPlatformTime::Seconds()+1.5;
            while(Task.IsValid()&&!Task.IsReady()&&FPlatformTime::Seconds()<End)FPlatformProcess::Sleep(.01f);
            if(Task.IsValid()&&!Task.IsReady())FPlatformProcess::TerminateProc(Proc);
            if(Task.IsValid())Task.Wait();
            FPlatformProcess::ClosePipe(nullptr,Pipe);
            while(FPlatformProcess::IsProcRunning(Proc)&&FPlatformTime::Seconds()<End)FPlatformProcess::Sleep(.01f);
            if(FPlatformProcess::IsProcRunning(Proc))FPlatformProcess::TerminateProc(Proc);
            FPlatformProcess::CloseProc(Proc);
        });
    }

    bool Start(const FString& Exe,const FString& Args,bool Hidden=false)
    {
        void* Out=nullptr;
        void* In=nullptr;
        ON_SCOPE_EXIT{FPlatformProcess::ClosePipe(In,Out);};
        // The plugin's input, movement timers and VVS callbacks share its STA thread.
        // Let ordinary view snapshots fit in stdout between game ticks.
        SECURITY_ATTRIBUTES Security={sizeof(SECURITY_ATTRIBUTES),nullptr,true};
        constexpr DWORD ViewPipeBytes=512*1024; // A 315-rule vTank meta frame is about 280 KB.
        if(!::CreatePipe(&Read,&Out,&Security,ViewPipeBytes)||!::SetHandleInformation(Read,HANDLE_FLAG_INHERIT,0)||
            !FPlatformProcess::CreatePipe(In,Write,true))return false;
        Process=FPlatformProcess::CreateProc(*Exe,*Args,false,Hidden,Hidden,&ProcessId,0,*FPaths::GetPath(Exe),Out,In,Out);
        return Process.IsValid();
    }

    void SyncPlayer(UACEClientSubsystem& Client)
    {
        const int32 Id=Client.GetSessionState()==EACESessionState::InWorld?Client.GetPlayerGuid():0;
        const FString World=Id?Client.GetServerName():FString();
        const bool Request=Player && Client.GetSession() && Client.GetSession()->IsLogOffPending();
        if(Request && !LogoffRequested)Pending+=TEXT("LOGOFFREQUEST\n");
        LogoffRequested=Request;
        if(Player==Id&&Server==World)return;
        Markers.Reset();
        SharedState.Reset();SharedSent.Reset();
        Pending+=FString::Printf(TEXT("SHAREDSESSION\t%d\n"),++SharedEpoch);
        NextSortRetry=0;
        if(Player)
        {
            Pending+=TEXT("LOGOFF\n");
            RestartOnLogoffComplete=Command==TEXT("ac+");
        }
        Detach();
        InPortal=false;
        WireQueue.Empty();WireBytes=WireOffset=0;StorageBatch=false;
        Attacking=false;
        MovementKeys=0;MovementOverridden=false;MovementUntil=0;
        RequestedHeading.Reset();
        PendingAppraisals.Reset();
        NextAppraisalBatch=0;
        Player=0;
        Server.Reset();
        // Leave the old character immediately, even if the new create is late.
        const auto* Self=Id?Client.FindWorldObject(Id):nullptr;
        if(!Self||Self->Name.IsEmpty()||(WorldEvents&&!Client.GetSession()->HasPlayerDescription()))return;
        Player=Id;
        Server=World;
        if(Command==TEXT("mt"))
        {
            Desktop(Client);
            Pending+=TEXT("MAGACCOUNT\t")+FBase64::Encode(AccountKey(Client.GetSession()->GetAccountName()))+TEXT("\n");
        }
        Entering=WorldEvents;
        Sent.Reset(); SentPositions.Reset(); LastState.Reset(); LastSkills.Reset(); LastAuras.Reset(); LastSpellbook.Reset(); LastCell=0; LastQuote=0; LastVendor=0; NextStock=INDEX_NONE; NextSkills=0;
        Pending+=FString::Printf(TEXT("%s\t%d\t%s\t%s\n"),Entering?TEXT("BEGIN"):TEXT("LOGIN"),Player,*FBase64::Encode(Self->Name.Left(128)),*FBase64::Encode(World.Left(256)));
        if(Entering)
        {
            const auto& Session=*Client.GetSession();
            if(WantsRoster)
            {
                Pending+=TEXT("ROSTER");
                for(const auto& Character:Session.GetCharacters())
                    Pending+=FString::Printf(TEXT("\t%d\t%s"),Character.CharacterId,*FBase64::Encode(Character.Name.Left(128)));
                Pending+=TEXT("\n");
            }
            Pending+=ACEDecalData::Properties(Session);
            Pending+=ACEDecalData::CharacterVectors(Session);
            Pending+=ACEDecalData::CharacterOptions(Session);
        }
    }

    FString TakeWriteBatch()
    {
        if(SharedReplies.IsEmpty())return MoveTemp(Pending);
        SharedReplies+=Pending;
        Pending.Reset();
        return MoveTemp(SharedReplies);
    }

    bool Flush()
    {
        if(Writing.IsValid())
        {
            if(!Writing.IsReady())return Pending.Len()<65536;
            if(!Writing.Get())return false;
        }
        if(!SharedReplies.IsEmpty()||!Pending.IsEmpty())
        {
            FString Batch=TakeWriteBatch();
            Batch.LeftChopInline(1); // WritePipe appends the last newline.
            Writing=Async(EAsyncExecution::ThreadPool,[Pipe=Write,Batch=MoveTemp(Batch)]{return FPlatformProcess::WritePipe(Pipe,Batch);});
        }
        return true;
    }
};

void UACEPluginSubsystem::OpenDecalView(const FString& Id,int32 View)
{
    auto Host=DecalHosts.FindRef(Id);
    if(Host && Host->Ready && Host->Pending.Len()<48000 && (View==0 || Host->Entries.Contains(View)))
    {
        Host->Pending+=FString::Printf(TEXT("OPEN\t%d\n"),View);
    }
}

void UACEPluginSubsystem::GetDecalSurfaces(TArray<TSharedPtr<FACEDecalSurface>>& Out) const
{
    for(const auto& Pair:DecalHosts)
        for(const auto& Surface:Pair.Value->Surfaces)Out.Add(Surface.Value);
}
bool UACEPluginSubsystem::ApplyDecalMovement(bool Manual,bool Blocked,float& Forward,float& Strafe,float& Turn,bool& Running,TOptional<float>& TurnBearing)
{
    bool Driving=false;
    for(const auto& Pair:DecalHosts)
    {
        if(!Pair.Value->ApplyMovementKeys(Manual,Forward,Turn,Running,Blocked,&Strafe))continue;
        Driving=true;
        if(Pair.Value->MovementKeys&24)TurnBearing=Pair.Value->MovementBearing;
    }
    return Driving;
}

void UACEPluginSubsystem::DecalInput(const TSharedPtr<FACEDecalSurface>& Surface,int32 Control,const FString& Event)
{
    if(!Surface||Event.Contains(TEXT("\n"))||Event.Contains(TEXT("\r"))||Event.Len()>24000)return;
    const auto Bridge=DecalHosts.FindRef(Surface->Owner);
    if(!Bridge||Bridge->Surfaces.FindRef(Surface->View)!=Surface||Bridge->Pending.Len()+Event.Len()>48000)return;
    Bridge->Pending+=FString::Printf(TEXT("INPUT\t%d\t%d\t%s\n"),Surface->View,Control,*Event);
    Bridge->NextViews=0;
}

void UACEPluginSubsystem::AppendDecalButtons(SStackBox& Buttons)
{
    TArray<FString> Ids;
    DecalHosts.GetKeys(Ids);
    Ids.Sort();
    const TWeakObjectPtr<UACEPluginSubsystem> Weak(this);
    for(const auto& Id:Ids)ACEDecalBar::Append(Buttons,Id,DecalHosts[Id]->Entries,[Weak,Id](int32 View)
    {
        if(Weak.IsValid())Weak->OpenDecalView(Id,View);
    });
}

void UACEPluginSubsystem::AppendDecalMarkers(TArray<FACEPluginMarker>& Out,const UACEClientSubsystem& Client) const
{
    for(const auto& Pair:DecalHosts)
    {
        const auto& Host=Pair.Value;
        if(!Host||Host->Player!=Client.GetPlayerGuid()||Host->Server!=Client.GetServerName())continue;
        for(const auto& Marker:Host->Markers)
        {
            if(Out.Num()>=128)return;
            auto Copy=Marker.Value;Copy.InstanceKey=Pair.Key+TEXT(".")+FString::FromInt(Marker.Key);Out.Add(MoveTemp(Copy));
        }
    }
}

const FACEPluginTerrain* UACEPluginSubsystem::GetDecalTerrain(const UACEClientSubsystem& Client) const
{
    for(const auto& Pair:DecalHosts)
    {
        const auto& Host=Pair.Value;
        if(Host&&Host->Ready&&Host->Player==Client.GetPlayerGuid()&&Host->Server==Client.GetServerName()&&Host->Terrain.Active())return &Host->Terrain;
    }
    return nullptr;
}

namespace
{
    FString DecalStartFile(const FString& Directory,const FString& Id)
    {
        return Directory/(FBase64::Encode(Id).Replace(TEXT("/"),TEXT("_")).Replace(TEXT("+"),TEXT("-"))+TEXT(".plugin"));
    }
    bool IsDecalHash(const FString& Hash)
    {
        if(Hash.Len()!=64)return false;
        for(TCHAR Ch:Hash)if(!FChar::IsHexDigit(Ch))return false;
        return true;
    }
    bool RememberDecalStart(const FString& Directory,const FString& Id,const FString& Path,const FString& Type,const FString& Hash)
    {
        const FString File=DecalStartFile(Directory,Id);
        const FString Record=Id+TEXT("=")+FBase64::Encode(Path)+TEXT("|")+FBase64::Encode(Type)+TEXT("|")+Hash;
        FString Previous;
        if(FFileHelper::LoadFileToString(Previous,*File)&&Previous==Record)return true;
        if(!IFileManager::Get().MakeDirectory(*Directory,true))return false;
        const FString Temp=File+FGuid::NewGuid().ToString()+TEXT(".tmp");
        ON_SCOPE_EXIT{IFileManager::Get().Delete(*Temp,false);};
        return FFileHelper::SaveStringToFile(Record,*Temp,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)&&
            IFileManager::Get().Move(*File,*Temp,true);
    }
    bool ForgetDecalStart(const FString& Directory,const FString& Id)
    {
        return IFileManager::Get().Delete(*DecalStartFile(Directory,Id),false);
    }
    TArray<FString> SavedDecalStarts(const FString& Directory)
    {
        TArray<FString> Files,Records;
        IFileManager::Get().FindFiles(Files,*(Directory/TEXT("*.plugin")),true,false);
        for(const FString& File:Files)
        {
            FString Record;
            if(FFileHelper::LoadFileToString(Record,*(Directory/File)))Records.Add(MoveTemp(Record));
        }
        return Records;
    }
    bool ReadDecalStart(const FString& Record,FString& Id,FString& File,FString& Type,FString& Hash)
    {
        FString Value;
        TArray<FString> Parts;
        if(!Record.Split(TEXT("="),&Id,&Value)||Id.IsEmpty())return false;
        Value.ParseIntoArray(Parts,TEXT("|"),false);
        if(Parts.Num()!=3||!IsDecalHash(Parts[2])||!FBase64::Decode(Parts[0],File))return false;
        Type.Reset();
        if(!Parts[1].IsEmpty()&&!FBase64::Decode(Parts[1],Type))return false;
        Hash=Parts[2];
        return true;
    }
}

void UACEPluginSubsystem::NotifyMagViewportClick(int32 X,int32 Y)
{
    for(const auto& P:DecalHosts)if(P.Value&&P.Value->Command==TEXT("mt")&&P.Value->Ready&&P.Value->Player&&!P.Value->Entering&&P.Value->Pending.Len()<32000)
        P.Value->Pending+=FString::Printf(TEXT("MAGCLICK\t%d\t%d\n"),X,Y);
}

bool UACEPluginSubsystem::TryMagFilterFastQuit()
{
    const auto* GI=GetGameInstance();
    if(!GI||!GI->GetWorld()||GI->GetWorld()->WorldType!=EWorldType::Game)return false;
    const auto* Client=GI->GetSubsystem<UACEClientSubsystem>();
    const auto* VP=GI->GetGameViewportClient();
    if(!Client||Client->GetSessionState()!=EACESessionState::CharacterSelect||!VP)return false;
    for(const auto& P:DecalHosts)if(P.Value&&P.Value->Command==TEXT("mf")&&P.Value->Ready)
        if(auto Window=VP->GetWindow()){Window->RequestDestroyWindow();return true;}
    return false;
}

int32 UACEPluginSubsystem::GetMagFrameCap(bool InWorld,bool Focused) const
{
    int32 Cap=0;
    for(const auto& P:DecalHosts)if(P.Value&&P.Value->Ready)
    {
        const auto& H=*P.Value;
        if(InWorld?(H.Command!=TEXT("mt")||!H.Player):(H.Command!=TEXT("mf")))continue;
        auto Limit=[&](int32 V,int32 Minimum){if(V>=Minimum)Cap=Cap?FMath::Min(Cap,V):V;};
        Limit(H.MagFPS,InWorld?20:10);
        if(InWorld&&!Focused)Limit(H.MagBackgroundFPS,11);
    }
    return Cap;
}

void UACEPluginSubsystem::RestoreDecalStarts(bool Filters)
{
    for(const FString& Record:SavedDecalStarts(UserDirectory()/TEXT("Decal/Started")))
    {
        FString Id,File,Type,Hash;
        if(ReadDecalStart(Record,Id,File,Type,Hash)&&!HasDecalHost(Id)&&FPaths::FileExists(File)&&
            Filters==(Type==TEXT("MagFilter.FilterCore")||Type==TEXT("ThwargFilter.FilterCore")||(Type.IsEmpty()&&(FPaths::GetBaseFilename(File).Equals(TEXT("MagFilter"),ESearchCase::IgnoreCase)||FPaths::GetBaseFilename(File).Equals(TEXT("ThwargFilter"),ESearchCase::IgnoreCase)))))
            ToggleDecalHost(Id,File,false,Type,Hash);
    }
}

void UACEPluginSubsystem::ToggleDecalHost(const FString& Id,const FString& DllPath,bool Browse,const FString& EntryType,const FString& SavedHash)
{
    if(const auto DecalHost=DecalHosts.FindRef(Id))
    {
        const bool Forgotten=ForgetDecalStart(UserDirectory()/TEXT("Decal/Started"),Id);
        DecalHosts.Remove(Id);
        GetGameInstance()->GetSubsystem<UACEClientSubsystem>()->ReleaseDecalChat(Id);
        ++DecalBarRevision;
        ++DecalViewRevision;
        if(DecalHosts.IsEmpty())
        {
            FTSTicker::GetCoreTicker().RemoveTicker(DecalTicker);
            DecalTicker.Reset();
        }
        Notice=Forgotten?TEXT("Decal host stopped."):TEXT("Plugin stopped, but its saved start could not be removed.");
        return;
    }
    const FString Exe=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("Binaries/Win64/ACDecalHost.exe"));
    auto NewHost=MakeShared<FACEDecalHost>();
    FString Path=DllPath.TrimStartAndEnd().TrimQuotes();
    if(!Browse && Path.IsEmpty()){Notice=TEXT("Enter a plugin DLL path or choose Browse for DLL.");return;}
    // Base64 preserves spaces and Unicode and keeps editable paths out of the command-line grammar.
    FString Args=FString::Printf(TEXT("--parent %u"),FPlatformProcess::GetCurrentProcessId());
    if(!Path.IsEmpty())Args+=FString::Printf(TEXT(" %s %s"),Browse?TEXT("--browse"):TEXT("--plugin"),*FBase64::Encode(Path));
    if(!Path.IsEmpty()&&!EntryType.IsEmpty())Args+=TEXT(" --type ")+FBase64::Encode(EntryType);
    NewHost->EntryType=EntryType;
    if(!SavedHash.IsEmpty())Args+=TEXT(" --saved ")+SavedHash;
    if(!FPaths::FileExists(Exe)||!NewHost->Start(Exe,Args))
    {
        Notice=TEXT("The Windows Decal host is unavailable. Check ACDecalHost.exe in the client installation.");
        return;
    }
    Notice=Browse?TEXT("Choose the plugin DLL in the Windows file picker."):
        TEXT("Starting Decal plugin.");
    DecalHosts.Add(Id,NewHost);
    if(!DecalTicker.IsValid())DecalTicker=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this,&UACEPluginSubsystem::TickDecalHost),.05f);
}

bool UACEPluginSubsystem::SendDecalCommand(const FString& Command,const FString& Arguments)
{
    for(const auto& Pair:DecalHosts)
    {
        const auto& Bridge=Pair.Value;
        if(!Bridge||!Bridge->Ready||(Bridge->Command!=(Command==TEXT("sssort")?TEXT("sort"):Command)
            && !Bridge->CommandPrefixes.Contains(Command)))continue;
        Notice.Reset();
        auto& Client=*GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
        Bridge->SyncPlayer(Client);
        if(!Bridge->Player||Bridge->Entering||Bridge->Pending.Len()>=32000||Arguments.Len()>4096)
            Notice=TEXT("The Decal plugin cannot take this command yet.");
        else Bridge->Pending+=TEXT("COMMAND\t")+FBase64::Encode(TEXT("/")+Command+(Arguments.IsEmpty()?FString():TEXT(" ")+Arguments))+TEXT("\n");
        return true;
    }
    return false;
}

void UACEPluginSubsystem::ForwardDecalChat(const FString& Line,int32 Color)
{
    for(const auto& Pair:DecalHosts)if(Pair.Value->Displaying)return;
    auto& Client=*GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    for(const auto& Pair:DecalHosts)
    {
        const auto& Host=Pair.Value;
        if(!Host||!Host->Ready)continue;
        Host->SyncPlayer(Client);
        if(!Host->Player||Host->Entering||Host->Player!=Client.GetPlayerGuid()||Host->Pending.Len()>=48000)continue;
        const FString* RetailLine = Client.GetRetailChatLine();
        const FString& Text = RetailLine ? *RetailLine : Line;
        if(Host->InterceptsChat)
            if(const uint64 Ticket=Client.ClaimDecalChat(Pair.Key))
            {
                const uint32 Windows=Client.CurrentChatWindows & 0x1f;
                const int32 Target=FMath::IsPowerOfTwo(Windows)&&Windows ? FMath::FloorLog2(Windows)+1 : 0;
                Host->Pending+=FString::Printf(TEXT("CHATQUERY\t%llu\t%d\t%d\t%d\t%s\n"),Ticket,Color,
                    ACEChatMessageType::IsTransientNotice(Color)?1:0,Target,*FBase64::Encode(Text.Left(16384)));
                continue;
            }
        if(Color!=ACEChatMessageType::TransientInfo)
            Host->Pending+=FString::Printf(TEXT("CHAT\t%d\t%s\n"),Color,*FBase64::Encode(Text.Left(16384)));
    }
}

void UACEPluginSubsystem::ClickDecalChatLink(int32 Id,const FString& Payload,TFunction<void()> OnUnhandled)
{
    auto* Client=GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    TSet<FString> Readers;
    for(const auto& Pair:DecalHosts)
    {
        const auto& Host=Pair.Value;
        if(Host && Host->Ready && Host->WantsChatClicks && Host->Player && Host->Player==Client->GetPlayerGuid() &&
            !Host->Entering && Host->Pending.Len()<48000)Readers.Add(Pair.Key);
    }
    const uint64 Ticket=Client->DeferDecalChatClick(Readers,MoveTemp(OnUnhandled));
    if(!Ticket)return;
    const FString Record=FString::Printf(TEXT("CLICKQUERY\t%llu\t%d\t%s\n"),Ticket,Id,*FBase64::Encode(Payload));
    for(const FString& Reader:Readers)
    {
        if(auto* Host=DecalHosts.Find(Reader))(*Host)->Pending+=Record;
        else Client->ReleaseDecalChat(Reader);
    }
}

bool UACEPluginSubsystem::TickDecalHost(float)
{
    ACE_PROFILE_SCOPE(Decal);
    auto& Client=*GetGameInstance()->GetSubsystem<UACEClientSubsystem>();
    const auto* Desktop=IsWorldViewHidden()?Cast<AACEPlayerController>(GetGameInstance()->GetFirstLocalPlayerController()):nullptr;
    const bool PublishViews=!Desktop||!Desktop->IsDesktopInterfaceHidden()||Desktop->IsWorldTransitionActive();
    TArray<TPair<FString,TSharedPtr<FACEDecalHost>>> Restart;
    for(auto It=DecalHosts.CreateIterator();It;++It)
    {
        const auto Bridge=It.Value();
        if(!Bridge)continue;
#if WITH_DEV_AUTOMATION_TESTS
        auto* Hunt=FACEHuntHostTiming::Active;
        const uint64 Started=Hunt && Hunt->World==GetWorld() ? FPlatformTime::Cycles64() : 0;
        ON_SCOPE_EXIT
        {
            if(Started && Hunt==FACEHuntHostTiming::Active && Bridge->Ready)
            {
                auto& Host=Hunt->Hosts.FindOrAdd(Bridge->ProcessId);
                if(Host.Name.IsEmpty()) Host.Name=FPaths::GetBaseFilename(Bridge->PluginPath);
                Host.Cycles+=FPlatformTime::Cycles64()-Started;
                if(Bridge->Player && !Bridge->Entering && Bridge->Command==TEXT("vt"))
                {
                    Hunt->TankAt=FPlatformTime::Seconds();
                    Hunt->Moving=(Bridge->MovementKeys & ~4)!=0;
                }
            }
        };
#endif
        // The original ThwargFilter keeps its launcher watcher and queues in process statics.
        const auto Session=Client.GetSession();
        if(Bridge->Command==TEXT("tf") && Session && !Bridge->MagAccount.IsEmpty() &&
            !Session->GetAccountName().IsEmpty() && (Bridge->MagAccount!=Session->GetAccountName() || Bridge->MagScope!=Session->GetClientChannelScope()))
        {
            Restart.Emplace(It.Key(),Bridge);
            Client.ReleaseDecalChat(It.Key());
            It.RemoveCurrent();
            continue;
        }
        Bridge->Incoming+=FPlatformProcess::ReadPipe(Bridge->Read);
        int32 Consumed=0,GeometryQueries=0;
        bool LoggedOff=false;
        for(int32 Count=0;Count<96;++Count)
        {
            const FStringView Remaining=FStringView(Bridge->Incoming).RightChop(Consumed);
            int32 End;
            if(!Remaining.FindChar('\n',End))break;
            FString Line(Remaining.Left(End));
            Line.TrimEndInline();
            // Preserve order for commands and complete salvage batches when the action budget refills.
            if(Bridge->Actions>=12&&FPlatformTime::Seconds()<Bridge->ActionWindow&&
                Line.StartsWith(TEXT("ACTION\t"))&&(Line.Contains(TEXT("\tCHATCOMMAND\t"))||
                    Line.Contains(TEXT("\tSALVAGE\t"))))break;
            Consumed+=End+1;
            if(Line==TEXT("LOGOFFCOMPLETE") && Bridge->RestartOnLogoffComplete){LoggedOff=true;break;}
            if(Line.StartsWith(TEXT("MAGENTER\t"))){Bridge->EnterMagCharacter(Client,Line);continue;}
            if(Line.StartsWith(TEXT("CLICKRESULT\t")) && Bridge->WantsChatClicks)
            {
                TArray<FString> Fields;Line.ParseIntoArray(Fields,TEXT("\t"),false);
                uint64 Ticket=0;
                if(Fields.Num()==3 && LexTryParseString(Ticket,*Fields[1]) && (Fields[2]==TEXT("0") || Fields[2]==TEXT("1")))
                    Client.ResolveDecalChat(It.Key(),Ticket,Fields[2]==TEXT("1"),false);
                continue;
            }
            if(Line.StartsWith(TEXT("CHATRESULT\t"))&&Bridge->InterceptsChat)
            {
                TArray<FString> F;Line.ParseIntoArray(F,TEXT("\t"),false);uint64 Ticket=0;
                if(F.Num()==4&&LexTryParseString(Ticket,*F[1])&&(F[2]==TEXT("0")||F[2]==TEXT("1"))&&(F[3]==TEXT("0")||F[3]==TEXT("1")))
                    Client.ResolveDecalChat(It.Key(),Ticket,F[2]==TEXT("1"),F[3]==TEXT("1"));
                continue;
            }
            if(Line.StartsWith(TEXT("MAGFPS\t"))&&Bridge->Ready&&(Bridge->Command==TEXT("mf")||Bridge->Command==TEXT("mt")))
            {
                TArray<FString> F;Line.ParseIntoArray(F,TEXT("\t"),false);int32 A,B;
                if(F.Num()==3&&LexTryParseString(A,*F[1])&&LexTryParseString(B,*F[2]))
                {Bridge->MagFPS=FMath::Clamp(A,0,1000);Bridge->MagBackgroundFPS=FMath::Clamp(B,0,1000);}
                continue;
            }
            if(Line.StartsWith(TEXT("SHARED"))){Bridge->ReceiveShared(Line,DecalHosts);continue;}
            if(Line.StartsWith(TEXT("ERROR\t")) && Line.Len()<=8192)
            {
                FString Detail;
                if(FBase64::Decode(Line.Mid(6),Detail) && !Detail.IsEmpty())Notice=Bridge->LastError=Detail.Left(1024);
                continue;
            }
            if(Line==TEXT("REGISTRY") && !Bridge->RegistryRequested && !Bridge->Ready)
            {
                Bridge->Desktop(Client);
                FString Error;
                Bridge->Registry=ACEDecalInstallation::Catalog(UserDirectory(),Error);
                if(auto* Dat=GetGameInstance()->GetSubsystem<UACEDatSubsystem>();Dat&&Dat->GetPortalDat())
                    Bridge->PortalImageIds=Dat->GetPortalDat()->GetFileIds(6);
                Bridge->RegistryRequested=true;
                Bridge->RegistryIndex=0;
                continue;
            }
            if(!Bridge->Ready && Line==TEXT("CHATWANT")){Bridge->InterceptsChat=true;continue;}
            if(!Bridge->Ready && Line==TEXT("IDWANT")){Bridge->WantsIdCompletion=true;continue;}
            if(!Bridge->Ready && Line==TEXT("ROSTERWANT")){Bridge->WantsRoster=true;continue;}
            if(!Bridge->Ready && Line==TEXT("ROTATIONWANT")){Bridge->WantsOrientation=true;continue;}
            if(!Bridge->Ready && Line==TEXT("CLICKWANT")){Bridge->WantsChatClicks=true;continue;}
            if(!Bridge->Ready && Line==TEXT("WIREWANT")){Bridge->WantsWire=true;continue;}
            if(Line.StartsWith(TEXT("GEOMETRY\t")))
            {
                Bridge->Geometry(Client,*this,Line);
                if(++GeometryQueries>=4)break;
                continue;
            }
            if(Line.StartsWith(TEXT("GETHUDART\t")))
            {
                uint32 Id=0;
                if(LexTryParseString(Id,*Line.Mid(10))&&(Id>>24)==6&&Bridge->RequestedArt.Num()<512&&!Bridge->RequestedArt.Contains(Id))
                {Bridge->RequestedArt.Add(Id);Bridge->PendingArt.Add(Id);}
                continue;
            }
            if(Bridge->ViewRequest && Line.StartsWith(TEXT("VIEW")))
            {
                if(Line==TEXT("VIEWSEND"))
                {
                    Bridge->ViewRequest=false;
                    Bridge->BuildingView=0;
                    Bridge->ViewData.Reset();
                    continue;
                }
                TArray<FString> Fields;
                Line.ParseIntoArray(Fields,TEXT("\t"),false);
                int32 View=0;
                if(Fields.Num()<2||!LexTryParseString(View,*Fields[1])||View==0)continue;
                if(Fields[0]==TEXT("VIEWPART")&&Fields.Num()==3&&Fields[2].Len()<=12000)
                {
                    if(Bridge->BuildingView!=View){Bridge->BuildingView=View;Bridge->ViewData.Reset();}
                    if(Bridge->ViewData.Len()<6*1024*1024)Bridge->ViewData+=Fields[2];
                }
                else if(Fields[0]==TEXT("VIEWSHOW")&&Bridge->BuildingView==View)
                {
                    auto Surface=Bridge->Surfaces.FindRef(View);
                    if(Surface||Bridge->Surfaces.Num()<96)
                    {
                        const bool New=!Surface;
                        if(New){Surface=MakeShared<FACEDecalSurface>();Surface->View=View;Surface->Owner=It.Key();}
                        const auto OldSize=Surface->Size;
                        const auto OldRequest=Surface->ResizeInput;
                        const auto OldSkin=Surface->SkinRevision;
                        const auto OldGhost=Surface->GhostRevision;
                        const auto OldOpacity=Surface->Opacity;
                        const auto OldPriority=Surface->Priority;
                        const auto OldPosition=Surface->Position;
                        if(Surface->Apply(Bridge->ViewData))
                        {
                            if(New)Bridge->Surfaces.Add(View,Surface);
                            if(New||OldSize!=Surface->Size||OldRequest!=Surface->ResizeInput||OldSkin!=Surface->SkinRevision||OldPosition!=Surface->Position||
                                OldGhost!=Surface->GhostRevision||OldOpacity!=Surface->Opacity||OldPriority!=Surface->Priority)
                                ++DecalViewRevision;
                        }
                    }
                    Bridge->ViewData.Reset();Bridge->BuildingView=0;
                }
                else if(Fields[0]==TEXT("VIEWRAISE"))
                {
                    if(auto Surface=Bridge->Surfaces.FindRef(View)){++Surface->Activation;++DecalViewRevision;}
                }
                else if(Fields[0]==TEXT("VIEWHIDE")&&Bridge->Surfaces.Remove(View))++DecalViewRevision;
                continue;
            }
            if(Bridge->Ready && (Line.StartsWith(TEXT("BAR\t"))||Line.StartsWith(TEXT("UNBAR\t"))))
            {
                if(ACEDecalBar::Apply(Line,Bridge->Entries))++DecalBarRevision;
                continue;
            }
            if(Line.StartsWith(TEXT("KEY"))){Bridge->ReceiveKey(Line,DecalHosts);continue;}
            if(Line==TEXT("TABLES")&&!Bridge->Ready){Bridge->LoadingTables=true;continue;}
            if(Line.StartsWith(TEXT("ACTION\t")))
            {
                Bridge->Action(Client,Line);
                if(Bridge->RequestedHeading.IsSet())
                {
                    MovementOwner=TEXT("decal.")+It.Key();
                    FaceHeading=Bridge->RequestedHeading;
                    MoveExpires=FPlatformTime::Seconds()+1.5;
                    Bridge->RequestedHeading.Reset();
                }
                continue;
            }
            if(Line.StartsWith(TEXT("TERRAIN\t")))
            {
                TArray<FString> Parts;
                Line.ParseIntoArray(Parts,TEXT("\t"),false);
                int32 Flags,Light,Slope,Water;
                if(Parts.Num()==5&&LexTryParseString(Flags,*Parts[1])&&Flags>=0&&Flags<=7&&
                    LexTryParseString(Light,*Parts[2])&&LexTryParseString(Slope,*Parts[3])&&LexTryParseString(Water,*Parts[4]))
                {
                    auto& Overlay=Bridge->Terrain;
                    Overlay.Dungeon=(Flags&1)!=0;Overlay.Slopes=(Flags&2)!=0;Overlay.Water=(Flags&4)!=0;
                    Overlay.LightColor=FLinearColor::FromSRGBColor(FColor(uint32(Light)));
                    Overlay.SlopeColor=FLinearColor::FromSRGBColor(FColor(uint32(Slope)));
                    Overlay.WaterColor=FLinearColor::FromSRGBColor(FColor(uint32(Water)));
                }
                continue;
            }
            if(Line.StartsWith(TEXT("MARK\t"))||Line.StartsWith(TEXT("UNMARK\t"))||Line.StartsWith(TEXT("ICONMARK\t"))||Line.StartsWith(TEXT("COORDMARK\t")))
            {
                TArray<FString> Parts;
                Line.ParseIntoArray(Parts,TEXT("\t"),false);
                int32 Player,Handle;
                if(Parts.Num()<3||!Bridge->Ready||!Bridge->Player||!LexTryParseString(Player,*Parts[1])||
                    Player!=Bridge->Player||!LexTryParseString(Handle,*Parts[2])||Handle<=0)continue;
                if(Parts[0]==TEXT("UNMARK")){Bridge->Markers.Remove(Handle);continue;}
                FACEPluginMarker Marker;
                if(Parts[0]==TEXT("COORDMARK"))
                {
                    const bool Attached=Parts.Num()==17;
                    if((!Attached && Parts.Num()!=16)||(!Bridge->Markers.Contains(Handle)&&Bridge->Markers.Num()>=128))continue;
                    if(Attached && (!LexTryParseString(Marker.Id,*Parts[16])||!Client.FindWorldObject(Marker.Id)))continue;
                    Marker.Shape=Parts[3];
                    if(Marker.Shape!=TEXT("VerticalArrow")&&Marker.Shape!=TEXT("Cube")&&Marker.Shape!=TEXT("Ring")&&
                        Marker.Shape!=TEXT("Text")&&Marker.Shape!=TEXT("Icon"))continue;
                    double V[9];bool Valid=true;
                    for(int32 I=0;I<9;++I)Valid&=LexTryParseString(V[I],*Parts[I+4])&&FMath::IsFinite(V[I]);
                    int32 Color,Mode;
                    if(!Valid||!LexTryParseString(Color,*Parts[13])||!LexTryParseString(Mode,*Parts[14])||Mode<0||Mode>3||
                        Parts[15].Len()>1024||(Parts[15]!=TEXT("-")&&!FBase64::Decode(Parts[15],Marker.Label)))continue;
                    if(FMath::Abs(V[0])>103||FMath::Abs(V[1])>103||FMath::Abs(V[2])>10000||
                        FMath::Abs(V[3])>103||FMath::Abs(V[4])>103||FMath::Abs(V[5])>10000)continue;
                    Marker.AtCoordinates=!Attached;Marker.Map=false;Marker.FaceCamera=Mode>=2;
                    if(Attached)
                        Marker.AnchorOffset=FACEPosition::AceVectorToUnreal({V[1],V[0],V[2]},100).GetClampedToMaxSize(2000.);
                    else
                        Marker.WorldPosition=FACEPosition::AceVectorToUnreal({(V[1]+101.95)*240.,(V[0]+101.95)*240.,V[2]},100);
                    if(Marker.Shape==TEXT("Icon"))
                    {
                        int32 IconId;
                        if(Attached||!LexTryParseString(IconId,*Marker.Label)||IconId<=0)continue;
                        Marker.Icon=FString::FromInt(IconId);
                        Marker.Label.Reset();
                    }
                    const FVector Direction=FACEPosition::AceVectorToUnreal({(V[4]-V[1])*240.,(V[3]-V[0])*240.,Mode==1?V[5]-V[2]:0.});
                    Marker.Orientation=Direction.Rotation();
                    Marker.TiltToCamera=Mode!=3;
                    Marker.IconScale={FMath::Clamp(V[6],0.01,240.),FMath::Clamp(V[7],0.01,240.),FMath::Clamp(V[8],0.01,240.)};
                    if(!Marker.Icon.IsEmpty())Marker.IconScale=Marker.IconScale.ComponentMin(FVector(4.));
                    Marker.Scale=float(Marker.IconScale.Z);
                    Marker.Color=FLinearColor::FromSRGBColor(FColor(uint32(Color)));
                    Bridge->Markers.Add(Handle,MoveTemp(Marker));continue;
                }
                if(Parts[0]==TEXT("ICONMARK"))
                {
                    if(Parts.Num()!=16||(!Bridge->Markers.Contains(Handle)&&Bridge->Markers.Num()>=128)||
                        !LexTryParseString(Marker.Id,*Parts[3])||!Client.FindWorldObject(Marker.Id)||Parts[4].Len()>90000)continue;
                    Marker.Icon=Parts[4];Marker.Overlay=Parts[5];Marker.Map=false;Marker.Shape=TEXT("icon");
                    double V[9];bool Valid=true;
                    for(int32 I=0;I<9;++I)Valid&=LexTryParseString(V[I],*Parts[6+I])&&FMath::IsFinite(V[I]);
                    if(!Valid)continue;
                    Marker.IconScale=FVector(FMath::Clamp(V[0],.01,4.),FMath::Clamp(V[1],.01,4.),FMath::Clamp(V[2],.01,4.));
                    Marker.AnchorOffset=FVector(V[3],V[4],V[5]).GetClampedToMaxSize(20)*100;
                    Marker.OrbitRadius=FMath::Clamp(V[6],0.,10.);Marker.OrbitPeriod=FMath::Clamp(V[7],0.,120.);Marker.Phase=V[8];Marker.FaceCamera=Parts[15]==TEXT("1");
                    Bridge->Markers.Add(Handle,MoveTemp(Marker));continue;
                }
                int32 Color;
                if((Parts.Num()!=9&&Parts.Num()!=10)||(!Bridge->Markers.Contains(Handle)&&Bridge->Markers.Num()>=128)||
                    !LexTryParseString(Marker.Id,*Parts[3])||!Client.FindWorldObject(Marker.Id)||!LexTryParseString(Color,*Parts[4])||
                    !LexTryParseString(Marker.Scale,*Parts[5])||!FMath::IsFinite(Marker.Scale)||
                    !LexTryParseString(Marker.BounceHeight,*Parts[6])||!FMath::IsFinite(Marker.BounceHeight)||
                    !LexTryParseString(Marker.BouncePeriod,*Parts[7])||!FMath::IsFinite(Marker.BouncePeriod))continue;
                Marker.AutoScale=Parts[8]==TEXT("1");
                if(Parts.Num()==10 && (!LexTryParseString(Marker.SpinPeriod,*Parts[9])||!FMath::IsFinite(Marker.SpinPeriod)))continue;
                Marker.Scale=FMath::Clamp(Marker.Scale,0.1f,4.f);
                Marker.BounceHeight=FMath::Clamp(Marker.BounceHeight,0.f,3.f);
                Marker.BouncePeriod=FMath::Clamp(Marker.BouncePeriod,0.f,10.f);
                Marker.Map=false;Marker.Shape=TEXT("arrow");
                Marker.Color=FLinearColor::FromSRGBColor(FColor(uint32(Color)));
                Bridge->Markers.Add(Handle,Marker);
                continue;
            }
            if(!Bridge->Ready&&Line.StartsWith(TEXT("PLUGIN\t")))
            {
                TArray<FString> Fields;
                Line.ParseIntoArray(Fields,TEXT("\t"),false);
                if(Fields.Num()==3&&IsDecalHash(Fields[2])&&FBase64::Decode(Fields[1],Bridge->PluginPath))
                    Bridge->Fingerprint=Fields[2];
                continue;
            }
            if(!Bridge->Ready&&(Line==TEXT("READY")||Line==TEXT("READY\tVWT")||Line==TEXT("READY\tuTank2")||Line==TEXT("READY\tGoArrow")||Line==TEXT("READY\tSSSort")||Line==TEXT("READY\tVIT")||Line==TEXT("READY\tHUDS")||Line==TEXT("READY\tMAG")||Line==TEXT("READY\tTargetHUD")||Line==TEXT("READY\tTreeStats")||Line==TEXT("READY\tMagFilter")||Line==TEXT("READY\tThwargFilter")||Line==TEXT("READY\tKEYS")||Line==TEXT("READY\tWORLD")||Line==TEXT("READY\tChaosHelper")||Line==TEXT("READY\tACPlus")||Line==TEXT("READY\tVirindiReporter")))
            {
                Bridge->Ready=true;
                Bridge->IsVirindiReporter=Line==TEXT("READY\tVirindiReporter");
                Bridge->Pending+=TEXT("CHATMODE\n");
                Bridge->WorldEvents=Line!=TEXT("READY")&&Line!=TEXT("READY\tMagFilter");
                if(Line==TEXT("READY\tMagFilter"))Bridge->Command=TEXT("mf");
                if(Line==TEXT("READY\tThwargFilter"))Bridge->Command=TEXT("tf");
                if(Line==TEXT("READY\tVWT"))Bridge->Command=TEXT("vwt");
                if(Line==TEXT("READY\tChaosHelper"))Bridge->Command=TEXT("ch");
                if(Line==TEXT("READY\tTreeStats"))Bridge->Command=TEXT("treestats");
                if(Line==TEXT("READY\tACPlus"))Bridge->Command=TEXT("ac+");
                if(Line==TEXT("READY\tTargetHUD"))Bridge->Command=TEXT("thud");
                Bridge->KeyEditor=Line==TEXT("READY\tKEYS");
                Bridge->SharedRole=Line==TEXT("READY\tuTank2")?TEXT("uTank2"):Line==TEXT("READY\tVIT")?TEXT("VirindiItemTool"):TEXT("");
                if(Line.EndsWith(TEXT("\tuTank2")))Bridge->Command=TEXT("vt");
                if(Line.EndsWith(TEXT("\tGoArrow")))Bridge->Command=TEXT("goarrow");
                if(Line==TEXT("READY\tVIT"))Bridge->Command=TEXT("vit");
                if(Line==TEXT("READY\tMAG"))Bridge->Command=TEXT("mt");
                if(Line.EndsWith(TEXT("\tSSSort")))Bridge->Command=TEXT("sort");
                Notice=Bridge->Command.IsEmpty()?TEXT("Managed Decal plugin running."):TEXT("Decal host ready for /")+Bridge->Command;
                if(!Bridge->PluginPath.IsEmpty()&&!Bridge->Fingerprint.IsEmpty()&&
                    !RememberDecalStart(UserDirectory()/TEXT("Decal/Started"),It.Key(),Bridge->PluginPath,Bridge->EntryType,Bridge->Fingerprint))
                    Notice=TEXT("Plugin started, but its startup choice could not be saved.");
                continue;
            }
            if(Bridge->Ready && Line.StartsWith(TEXT("COMMANDWANT\t")))
            {
                Bridge->RegisterCommandPrefix(Line.RightChop(12).ToLower());
                continue;
            }
            if(Bridge->Ready && Line.StartsWith(TEXT("CHATOUT\t")))
            {
                TArray<FString> Fields;
                Line.ParseIntoArray(Fields,TEXT("\t"),false);
                int32 Color,Target;
                FString Message;
                if(Fields.Num()==4 && Fields[3].Len()<=45000 && LexTryParseString(Color,*Fields[1]) &&
                    LexTryParseString(Target,*Fields[2]) && Target>=0 && Target<=5 && FBase64::Decode(Fields[3],Message))
                {
                    TGuardValue<bool> Display(Bridge->Displaying,true);
                    const uint8 Windows=Target ? FACEBufferedChatMessage::ExclusiveWindows | (1u<<(Target-1)) : 0;
                    Client.ReceiveChatMessage(Message,{},Color,INDEX_NONE,Windows);
                }
                continue;
            }
            // Plugins often print a greeting from Startup, before READY.
            if(!Line.RemoveFromStart(TEXT("TEXT\t"))||Line.Len()>16384)continue;
            FString Message;
            if(!FBase64::Decode(Line,Message)||Message.IsEmpty())continue;
            TGuardValue<bool> Display(Bridge->Displaying,true);
            Client.ReceiveChatMessage(TEXT("[Decal] ")+Message.Left(2048),FString(),ACEChatMessageType::System,ACEChatMessageType::Plugin);
        }
        if(LoggedOff)
        {
            Restart.Emplace(It.Key(),Bridge);
            Client.ReleaseDecalChat(It.Key());
            It.RemoveCurrent();
            ++DecalBarRevision;
            ++DecalViewRevision;
            continue;
        }
        if(Consumed)Bridge->Incoming.RightChopInline(Consumed,EAllowShrinking::No);
        Bridge->SyncKeyEditor(DecalHosts);
        Bridge->SyncShared(DecalHosts);
        for(auto Chord=Bridge->ChangedChords.CreateIterator();Chord&&Bridge->Pending.Len()<24000;++Chord)
        {
            Bridge->Pending+=FString::Printf(TEXT("CHORD\t%d\t%d\n"),Chord.Key(),Chord.Value());
            Chord.RemoveCurrent();
        }
        if(Bridge->RegistryIndex!=INDEX_NONE)
        {
            while(Bridge->RegistryIndex<Bridge->Registry.Num() && Bridge->Pending.Len()<24000)
            {
                const auto& P=Bridge->Registry[Bridge->RegistryIndex++];
                Bridge->Pending+=FString::Printf(TEXT("REG\t%s\t%s\t%s\t%s\t%d\t%s\n"),*P.Id,*FBase64::Encode(P.Name),
                    *FBase64::Encode(P.Object),*FBase64::Encode(P.Assembly),P.Enabled?1:0,*FBase64::Encode(FPaths::GetPath(P.DllPath)));
            }
            while(Bridge->PortalImageIndex<Bridge->PortalImageIds.Num() && Bridge->Pending.Len()<24000)
            {
                const int32 Count=FMath::Min(512,Bridge->PortalImageIds.Num()-Bridge->PortalImageIndex);
                Bridge->Pending+=TEXT("PORTALART\t")+FBase64::Encode(reinterpret_cast<const uint8*>(Bridge->PortalImageIds.GetData()+Bridge->PortalImageIndex),Count*4)+TEXT("\n");
                Bridge->PortalImageIndex+=Count;
            }
            if(Bridge->RegistryIndex==Bridge->Registry.Num()&&Bridge->PortalImageIndex==Bridge->PortalImageIds.Num())
            {
                Bridge->Pending+=TEXT("ENDREG\n");
                Bridge->RegistryIndex=INDEX_NONE;
                Bridge->Registry.Empty();Bridge->PortalImageIds.Empty();
            }
        }
        if(Bridge->LoadingTables&&!Bridge->Tables(GetGameInstance()->GetSubsystem<UACEDatSubsystem>()))
        {
            Notice=TEXT("Load the game files before starting a plugin that uses the spell table.");
            Client.ReleaseDecalChat(It.Key());
            It.RemoveCurrent();
            ++DecalBarRevision;
            ++DecalViewRevision;
            continue;
        }
        // VIEWS serializes control trees and HUD pixels. This is separate
        // from the host's render callbacks, IPC, input, actions and data.
        // Always drain an outstanding reply and refresh immediately on return.
        if(!PublishViews)Bridge->NextViews=0;
        if(PublishViews&&Bridge->Ready)Bridge->SupplyHudIcon(GetGameInstance()->GetSubsystem<UACEDatSubsystem>());
        if(PublishViews&&Bridge->Ready&&!Bridge->ViewRequest&&Bridge->Pending.Len()<24000&&FPlatformTime::Seconds()>=Bridge->NextViews)
        {
            Bridge->Pending+=TEXT("VIEWS\n");
            Bridge->ViewRequest=true;
            Bridge->NextViews=FPlatformTime::Seconds()+0.2;
        }
        if(Bridge->Ready)
        {
            Bridge->SyncPlayer(Client);
            if(Bridge->IsSelectorFilter())Bridge->SyncMagFilter(Client);
            if(Bridge->Command==TEXT("vt"))
            {
                bool Online=false;
                for(const auto& Other:DecalHosts)if(Other.Value&&Other.Value->Command==TEXT("mt")&&Other.Value->Ready&&
                    Bridge->Player&&Other.Value->Player==Bridge->Player&&Other.Value->Server==Bridge->Server&&!Other.Value->Entering){Online=true;break;}
                if(Online!=Bridge->MagToolsOnline){Bridge->MagToolsOnline=Online;Bridge->Pending+=Online?TEXT("MAGTOOLS\t1\n"):TEXT("MAGTOOLS\t0\n");}
            }
            Bridge->Desktop(Client);
            if(Bridge->Player&&!Bridge->Entering&&!Client.IsInPortalSpace())
                Bridge->FlushAppraisals(FPlatformTime::Seconds(),[&Client](int32 Id)
                {
                    if(Client.FindWorldObject(Id))Client.RequestBackgroundAppraisal(Id);
                });
            Bridge->Update(Client,*this);
            Bridge->DrainWire();
        }
        if(Bridge->WireOverflow)Bridge->LastError=TEXT("Decal plugin stopped because it could not keep up with game messages.");
        if(Bridge->WireOverflow||(Bridge->Incoming.Len()>256*1024&&!Bridge->Incoming.Contains(TEXT("\n")))||Bridge->Incoming.Len()>8*1024*1024||!FPlatformProcess::IsProcRunning(Bridge->Process)||!Bridge->Flush())
        {
            Notice=!Bridge->LastError.IsEmpty()?Bridge->LastError:Bridge->Ready?TEXT("Decal plugin exited or stopped responding."):TEXT("No Decal plugin started.");
            Client.ReleaseDecalChat(It.Key());
            It.RemoveCurrent();
            ++DecalBarRevision;
            ++DecalViewRevision;
        }
    }
    for(const auto& Pair:Restart)
        ToggleDecalHost(Pair.Key,Pair.Value->PluginPath,false,Pair.Value->EntryType,Pair.Value->Fingerprint);
    Client.FinishMagChatPoll();
    if(!DecalHosts.IsEmpty())return true;
    DecalTicker.Reset();
    return false;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalSharedServicesTest,"ACE.Plugins.Decal.SharedServices",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalSharedServicesTest::RunTest(const FString&)
{
    auto Provider=MakeShared<FACEDecalHost>();auto Consumer=MakeShared<FACEDecalHost>();
    Provider->Ready=Consumer->Ready=true;Provider->SharedRole=TEXT("uTank2");
    for(const TCHAR* Prefix:{TEXT("od"),TEXT("tell"),TEXT("acueplugin"),TEXT("bad token")})Consumer->RegisterCommandPrefix(Prefix);
    TestTrue(TEXT("Managed command families leave client and chat commands alone"),
        Consumer->CommandPrefixes.Num()==1&&Consumer->CommandPrefixes.Contains(TEXT("od")));
    Provider->Player=Consumer->Player=43;Provider->Server=Consumer->Server=TEXT("World");Provider->SharedEpoch=2;
    Provider->ProcessId=FPlatformProcess::GetCurrentProcessId();Provider->Process=FPlatformProcess::OpenProcess(Provider->ProcessId);
    // The test only queries liveness. Release our borrowed handle before the
    // helper's owning destructor; never send input or terminate this process.
    ON_SCOPE_EXIT{FPlatformProcess::CloseProc(Provider->Process);Provider->Process.Reset();};
    TMap<FString,TSharedPtr<FACEDecalHost>> Peers;Peers.Add(TEXT("tank"),Provider);Peers.Add(TEXT("huds"),Consumer);
    auto State=[](int32 Player,int32 Epoch){return TEXT("SHAREDSTATE\tuTank2\t")+FBase64::Encode(FString::Printf(TEXT("{\"player\":%d,\"epoch\":%d,\"online\":true}"),Player,Epoch));};
    Provider->ReceiveShared(State(43,1),Peers);TestTrue(TEXT("Reject state from the previous login"),Provider->SharedState.IsEmpty());
    Provider->ReceiveShared(State(44,2),Peers);TestTrue(TEXT("Reject state for another player"),Provider->SharedState.IsEmpty());
    Provider->ReceiveShared(State(43,2),Peers);
    Consumer->ReceiveShared(TEXT("SHAREDWANT\tUnknown"),Peers);Consumer->SyncShared(Peers);
    TestTrue(TEXT("Unsubscribed helpers receive no peer state"),Consumer->Pending.IsEmpty());
    Consumer->ReceiveShared(TEXT("SHAREDWANT\tuTank2"),Peers);Consumer->SyncShared(Peers);
    TestFalse(TEXT("A Tank-only reference does not expose Item Tool"),Consumer->Pending.Contains(TEXT("VirindiItemTool")));
    TestTrue(TEXT("Same-client provider discovered"),Consumer->Pending.Contains(TEXT("SHAREDSTATE\tuTank2\t")+FString::FromInt(Provider->ProcessId)+TEXT("\t")));
    Consumer->Pending.Reset();Consumer->SyncShared(Peers);TestTrue(TEXT("Unchanged services do not resend"),Consumer->Pending.IsEmpty());
    const FString Call=TEXT("SHAREDCALL\t")+FString::FromInt(Provider->ProcessId)+TEXT("\t43\t")+FBase64::Encode(TEXT("{\"op\":\"ForceBuff\",\"epoch\":2}"));
    Consumer->ReceiveShared(Call,Peers);TestTrue(TEXT("Remote reaches owning STA input"),Provider->Pending.StartsWith(TEXT("SHAREDCALL\t43\t")));
    const FString RemoteCall=Provider->Pending;
    const FString WorldUpdate=FString::ChrN(31999,TEXT('x'))+TEXT("\n");
    Provider->Pending=WorldUpdate;
    Consumer->ReceiveShared(Call,Peers);
    TestEqual(TEXT("Remote input follows a queued world update exactly once"),Provider->Pending,WorldUpdate+RemoteCall);
    Provider->Pending=FString::ChrN(65530,TEXT('x'));
    Consumer->ReceiveShared(Call,Peers);
    TestTrue(TEXT("A full queue returns an error to the remote"),Provider->Pending.Len()==65530&&Consumer->Pending.Contains(TEXT("SHAREDERROR\t")));
    Provider->Pending.Reset();Consumer->Server=TEXT("Other");Consumer->ReceiveShared(Call,Peers);
    TestTrue(TEXT("Same GUID on a different server cannot call the provider"),Provider->Pending.IsEmpty());
    Consumer->Server=TEXT("World");TMap<FString,TSharedPtr<FACEDecalHost>> OtherClient;OtherClient.Add(TEXT("huds"),Consumer);
    Consumer->ReceiveShared(Call,OtherClient);TestTrue(TEXT("Another client's helpers cannot be discovered by process id"),Provider->Pending.IsEmpty());
    Consumer->Pending.Reset();Consumer->SyncShared(OtherClient);
    TestTrue(TEXT("Stopped provider immediately becomes unavailable"),Consumer->Pending.Contains(TEXT("SHAREDSTATE\tuTank2\t0\t")));
    Consumer->ProcessId=FPlatformProcess::GetCurrentProcessId();Consumer->Process=FPlatformProcess::OpenProcess(Consumer->ProcessId);Consumer->SharedEpoch=7;
    ON_SCOPE_EXIT{FPlatformProcess::CloseProc(Consumer->Process);Consumer->Process.Reset();};
    const FString Request=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto Query=[&](int32 Epoch){return TEXT("SHAREDQUERY\t")+FString::FromInt(Provider->ProcessId)+TEXT("\t43\t")+Request+TEXT("\t")+
        FBase64::Encode(FString::Printf(TEXT("{\"op\":\"Classify\",\"epoch\":%d,\"id\":51}"),Epoch));};
    Consumer->Pending.Reset();Consumer->ReceiveShared(Query(1),Peers);
    TestTrue(TEXT("Stale query receives an error without reaching the new character"),Provider->Pending.IsEmpty()&&Consumer->TakeWriteBatch().StartsWith(TEXT("SHAREDRESULT\t")));
    const FString Snapshot=FString::ChrN(30000,TEXT('x'))+TEXT("\n");
    Provider->Pending=Snapshot;
    Consumer->ReceiveShared(Query(2),Peers);
    TestTrue(TEXT("Loot query follows queued world updates and preserves caller identity"),Provider->TakeWriteBatch().StartsWith(Snapshot+TEXT("SHAREDQUERY\t")+FString::FromInt(Consumer->ProcessId)+TEXT("\t7\t")+Request));
    const FString Answer=TEXT("SHAREDRESULT\t")+FString::FromInt(Consumer->ProcessId)+TEXT("\t7\t")+Request+TEXT("\t")+
        FBase64::Encode(TEXT("{\"epoch\":2,\"valid\":true,\"needs\":false,\"action\":1,\"data\":0,\"rule\":\"Keep\"}"));
    Consumer->Pending=Snapshot;
    Provider->ReceiveShared(Answer,Peers);
    const FString Result=TEXT("SHAREDRESULT\t")+FString::FromInt(Provider->ProcessId)+TEXT("\t")+Request+TEXT("\t")+
        FBase64::Encode(TEXT("{\"epoch\":2,\"valid\":true,\"needs\":false,\"action\":1,\"data\":0,\"rule\":\"Keep\"}"))+TEXT("\n");
    TestEqual(TEXT("Authentic loot reply precedes the consumer's entire queued snapshot"),Consumer->TakeWriteBatch(),Result+Snapshot);
    Consumer->Pending.Reset();Consumer->SharedEpoch=8;Provider->ReceiveShared(Answer,Peers);
    TestTrue(TEXT("A reply cannot cross a consumer relog"),Consumer->TakeWriteBatch().IsEmpty());
    Provider->Pending.Reset();Consumer->Server=TEXT("Other");Consumer->ReceiveShared(Query(2),Peers);
    TestTrue(TEXT("Loot classification cannot cross servers"),Provider->Pending.IsEmpty()&&Consumer->TakeWriteBatch().StartsWith(TEXT("SHAREDRESULT\t")));
    return true;
}
#endif

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMagCompatibilityTest,"ACE.Plugins.Decal.MagCompatibility",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEMagCompatibilityTest::RunTest(const FString&)
{
    const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(false).CreateNavigation(false).CreateAISystem(false);
    auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
    auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);Context.SetCurrentWorld(World);
    auto* GI=NewObject<UGameInstance>(GEngine);World->SetGameInstance(GI);Context.OwningGameInstance=GI;
    GI->OnWorldChanged(nullptr,World);GI->Init();
    ON_SCOPE_EXIT{GI->Shutdown();GEngine->DestroyWorldContext(World);World->DestroyWorld(false);};
    auto* Client=GI->GetSubsystem<UACEClientSubsystem>();
    auto* Plugins=GI->GetSubsystem<UACEPluginSubsystem>();
    auto S=Client->GetSession();
    S->State=EACESessionState::CharacterSelect;S->ServerName=TEXT("Test realm");S->AccountName=TEXT("Local account");
    S->CharacterSelectionRevision=37;
    auto& A=S->Characters.AddDefaulted_GetRef();A.Name=TEXT("Zulu");A.CharacterId=70;
    auto& B=S->Characters.AddDefaulted_GetRef();B.Name=TEXT("Deleted");B.CharacterId=72;B.DeleteSeconds=90;
    auto Filter=MakeShared<FACEDecalHost>();Filter->Ready=true;Filter->Command=TEXT("mf");Filter->MagFPS=45;
    Plugins->DecalHosts.Add(TEXT("test-mf"),Filter);
    Filter->SyncMagFilter(*Client);
    TestTrue(TEXT("Filter receives selection epoch, no login credentials"),Filter->Pending.Contains(TEXT("MAGROSTER\t37\t1\t"))&&!Filter->Pending.Contains(FBase64::Encode(S->AccountName)));
    TestEqual(TEXT("Character select uses filter cap"),Plugins->GetMagFrameCap(false,true),45);
    TestFalse(TEXT("Stale roster ignored"),Filter->EnterMagCharacter(*Client,TEXT("MAGENTER\t36\t70")));
    TestFalse(TEXT("Deleted character rejected"),Filter->EnterMagCharacter(*Client,TEXT("MAGENTER\t37\t72")));
    TestFalse(TEXT("Unknown character rejected"),Filter->EnterMagCharacter(*Client,TEXT("MAGENTER\t37\t99")));
    TestTrue(TEXT("Enter request accepted by native selector"),Filter->EnterMagCharacter(*Client,TEXT("MAGENTER\t37\t70")));
    Filter->Pending.Reset();Filter->SyncMagFilter(*Client);
    TestEqual(TEXT("Enter transition observed without a new roster revision"),Filter->Pending,FString(TEXT("MAGSTART\n")));
    S->State=EACESessionState::InWorld;S->PlayerGuid=70;auto& Self=S->WorldObjects.Add(70);Self.Guid=70;Self.Name=TEXT("Zulu");
    Filter->Player=70;Filter->Pending.Reset();Filter->SyncMagFilter(*Client);Filter->SyncMagFilter(*Client);
    TestEqual(TEXT("Single materialization on world entry"),Filter->Pending,FString(TEXT("MAGMATERIALIZED\n")));
    auto MT=MakeShared<FACEDecalHost>();MT->Command=TEXT("mt");MT->Ready=MT->InterceptsChat=true;MT->Player=70;MT->Server=S->ServerName;
    MT->MagFPS=50;MT->MagBackgroundFPS=16;Plugins->DecalHosts.Add(TEXT("test-mt"),MT);
    TestEqual(TEXT("Unfocused game uses MagTools background limit"),Plugins->GetMagFrameCap(true,false),16);
    TestEqual(TEXT("Focused game uses MagTools foreground limit"),Plugins->GetMagFrameCap(true,true),50);
    auto CheckPacket=[&](FACEBinaryWriter& Packet,const FString& Expected)
    {
        MT->Pending.Reset();
        S->HandleGameMessage(Packet.GetData());
        TestTrue(TEXT("Retail display line from the wire: ")+Expected,
            MT->Pending.Contains(TEXT("\t")+FBase64::Encode(Expected)+TEXT("\n")));
        Client->FlushMagChat(true);
    };
    const FString Link=TEXT("<Tell:IIDString:1342177281:Scout>Scout<\\Tell>");
    for(bool Ranged:{false,true})
    {
        FACEBinaryWriter W; W.WriteUInt32(Ranged?ACEOpcode::HearRangedSpeech:ACEOpcode::HearSpeech);
        W.WriteString16L(TEXT("Malar Zojak"));W.WriteString16L(TEXT("Scout"));W.WriteUInt32(0x50000001);
        if(Ranged)W.WriteFloat(10.f);
        W.WriteUInt32(ACEChatMessageType::Spellcasting);
        CheckPacket(W,Link+TEXT(" says, \"Malar Zojak\""));
    }
    for(uint32 Id:{0x50000001u,0x80000002u})
    {
        FACEBinaryWriter W;W.WriteUInt32(ACEOpcode::GameEvent);W.WriteUInt32(70);W.WriteUInt32(1);W.WriteUInt32(ACEGameEvent::Tell);
        W.WriteString16L(TEXT("Hello"));W.WriteString16L(TEXT("Scout"));W.WriteUInt32(Id);W.WriteUInt32(70);W.WriteInt32(ACEChatMessageType::Tell);W.WriteUInt32(0);
        CheckPacket(W,(Id==0x50000001u?Link:FString(TEXT("Scout")))+TEXT(" tells you, \"Hello\""));
    }
    auto DirectTell=[&](uint32 From,uint32 To,const TCHAR* Name)
    {
        FACEBinaryWriter W;
        W.WriteUInt32(ACEOpcode::GameEvent);W.WriteUInt32(70);W.WriteUInt32(1);W.WriteUInt32(ACEGameEvent::Tell);
        W.WriteString16L(TEXT("buffs"));W.WriteString16L(Name);W.WriteUInt32(From);W.WriteUInt32(To);
        W.WriteUInt32(ACEChatMessageType::Tell);W.WriteUInt32(0);
        return W;
    };
    auto AdminTell=DirectTell(0x50000002,70,TEXT("+Guide^"));
    CheckPacket(AdminTell,TEXT("<Tell:IIDString:1342177282:+Guide>+Guide<\\Tell> tells you, \"buffs\""));
    auto Thought=DirectTell(70,70,TEXT("Zulu"));
    CheckPacket(Thought,TEXT("You think, \"buffs\""));
    auto OtherRecipient=DirectTell(0x50000001,0x50000002,TEXT("Scout"));
    MT->Pending.Reset();
    S->HandleGameMessage(OtherRecipient.GetData());
    TestFalse(TEXT("Another player's direct tell does not reach Decal"),MT->Pending.Contains(TEXT("CHATQUERY\t")));
    TestEqual(TEXT("A thought or another recipient's tell cannot redirect reply"),S->GetLastTellSenderName(),FString(TEXT("+Guide")));
    FACEBinaryWriter Channel;Channel.WriteUInt32(ACEOpcode::GameEvent);Channel.WriteUInt32(70);Channel.WriteUInt32(2);Channel.WriteUInt32(ACEGameEvent::ChannelBroadcast);
    Channel.WriteUInt32(ACEChatChannel::Fellow);Channel.WriteString16L(TEXT("Master Arbitrator"));Channel.WriteString16L(TEXT("Your fellowship is ready."));
    CheckPacket(Channel,TEXT("[Fellowship] <Tell:IIDString:0:Master Arbitrator>Master Arbitrator<\\Tell> says, \"Your fellowship is ready.\""));
    FACEBinaryWriter General;General.WriteUInt32(ACEOpcode::TurbineChat);General.WriteUInt32(0);General.WriteUInt32(ACETurbineChat::BlobEventBinary);
    for(int I=0;I<7;++I)General.WriteUInt32(0);
    General.WriteUInt32(ACETurbineChat::General);General.WritePackedUnicode(TEXT("Scout"));General.WritePackedUnicode(TEXT("Armor Self has expired."));
    General.WriteUInt32(12);General.WriteUInt32(0x50000001);General.WriteUInt32(0);General.WriteUInt32(ACETurbineChat::General);
    CheckPacket(General,TEXT("[General] <Tell:IIDString:0:Scout>Scout<\\Tell> says, \"Armor Self has expired.\""));
    FACEBinaryWriter Preformatted;Preformatted.WriteUInt32(ACEOpcode::ServerMessage);Preformatted.WriteString16L(TEXT("Scribe tells you, \"Hello.\""));Preformatted.WriteInt32(ACEChatMessageType::Tell);
    CheckPacket(Preformatted,TEXT("Scribe tells you, \"Hello.\""));
    const int32 Before=Client->GetChatHistory().Num();
    Client->ReceiveChatMessage(TEXT("hidden"),TEXT(""),1);Client->ReceiveChatMessage(TEXT("visible"),TEXT(""),1);
    if(TestEqual(TEXT("Both lines wait for original plugin decisions"),Client->MagChatQueue.Num(),2))
    {
        const uint64 First=Client->MagChatQueue[0].Id,Second=Client->MagChatQueue[1].Id;
        TestTrue(TEXT("Real bridge claims unique chat tickets"),First&&Second>First&&MT->Pending.Contains(TEXT("CHATQUERY\t")));
        Client->ResolveDecalChat(TEXT("test-mt"),Second,false,false);
        TestEqual(TEXT("Later decision cannot reorder chat"),Client->GetChatHistory().Num(),Before);
        Client->ResolveDecalChat(TEXT("test-mt"),First,true,false);
        if(TestEqual(TEXT("Filtered line omitted"),Client->GetChatHistory().Num(),Before+1))
            TestEqual(TEXT("Visible line retained"),Client->GetChatHistory().Last().Text,FString(TEXT("visible")));
    }
    Client->ReceiveChatMessage(TEXT("no host reply"),TEXT(""),1);
    if(TestEqual(TEXT("Unanswered line queued"),Client->MagChatQueue.Num(),1))
    {
        Client->MagChatQueue[0].Deadline=0;Client->FinishMagChatPoll();
        TestEqual(TEXT("A slow first frame allows a host poll"),Client->MagChatQueue.Num(),1);
        Client->FinishMagChatPoll();
        TestEqual(TEXT("Timeout shows the original line"),Client->GetChatHistory().Last().Text,FString(TEXT("no host reply")));
    }
    auto Peer=MakeShared<FACEDecalHost>();
    Peer->Ready=Peer->InterceptsChat=true;Peer->Player=70;Peer->Server=S->ServerName;
    Plugins->DecalHosts.Add(TEXT("test-vcs"),Peer);
    const int32 BeforeReaders=Client->GetChatHistory().Num();
    Client->ReceiveChatMessage(TEXT("two readers"),{},1);
    if(TestEqual(TEXT("Two readers share one pending line"),Client->MagChatQueue.Num(),1))
    {
        const uint64 Id=Client->MagChatQueue[0].Id;
        TestEqual(TEXT("Each registered reader has a vote"),Client->MagChatQueue[0].Readers.Num(),2);
        Client->ResolveDecalChat(TEXT("test-vcs"),Id,true,false);
        Client->ResolveDecalChat(TEXT("test-vcs"),Id,false,false);
        TestTrue(TEXT("Duplicate replies cannot finish another reader"),!Client->MagChatQueue.IsEmpty());
        Client->ReleaseDecalChat(TEXT("test-mt"));
        TestEqual(TEXT("Stopping a peer preserves a completed decision"),Client->GetChatHistory().Num(),BeforeReaders);
    }
    Plugins->DecalHosts.Remove(TEXT("test-vcs"));
    {
        int32 Defaults=0;
        TSet<FString> Readers={TEXT("one"),TEXT("two")};
        uint64 Ticket=Client->DeferDecalChatClick(Readers,[&Defaults]{++Defaults;});
        Client->ResolveDecalChat(TEXT("one"),Ticket,true,false);
        Client->ReleaseDecalChat(TEXT("two"));
        TestEqual(TEXT("A consumed link suppresses the tell prompt"),Defaults,0);
        Ticket=Client->DeferDecalChatClick(Readers,[&Defaults]{++Defaults;});
        Client->ResolveDecalChat(TEXT("two"),Ticket,false,false);
        TestEqual(TEXT("Wait for all link subscribers"),Defaults,0);
        Client->ResolveDecalChat(TEXT("one"),Ticket,false,false);
        Client->ResolveDecalChat(TEXT("one"),Ticket,false,false);
        TestEqual(TEXT("An unhandled link opens the prompt once"),Defaults,1);
    }
    Filter->Pending.Reset();S->State=EACESessionState::Disconnected;Filter->SyncMagFilter(*Client);
    TestEqual(TEXT("Disconnect invalidates roster only"),Filter->Pending,FString(TEXT("MAGCLEAR\n")));
    S->State=EACESessionState::CharacterSelect;++S->ConnectionGeneration;++S->CharacterSelectionRevision;
    Filter->SyncMagFilter(*Client);
    TestFalse(TEXT("Reconnect retains queues for this account"),Filter->Pending.Contains(TEXT("MAGRESET")));
    S->AccountName=TEXT("Second account");Filter->Pending.Reset();Filter->SyncMagFilter(*Client);
    TestTrue(TEXT("Switching account resets queues before roster"),Filter->Pending.StartsWith(TEXT("MAGRESET\nMAGROSTER")));
    Plugins->DecalHosts.Remove(TEXT("test-mt"));Plugins->DecalHosts.Remove(TEXT("test-mf"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalCombatSceneTest,"ACE.Plugins.Decal.CombatScene",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalCombatSceneTest::RunTest(const FString&)
{
    const auto Values=UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true)
        .CreateNavigation(false).CreateAISystem(false);
    auto* World=UWorld::CreateWorld(EWorldType::Game,false,NAME_None,nullptr,true,ERHIFeatureLevel::Num,&Values);
    auto& Context=GEngine->CreateNewWorldContext(EWorldType::Game);Context.SetCurrentWorld(World);
    auto* GI=NewObject<UGameInstance>(GEngine);World->SetGameInstance(GI);Context.OwningGameInstance=GI;
    GI->OnWorldChanged(nullptr,World);GI->Init();
    ON_SCOPE_EXIT{GI->Shutdown();GEngine->DestroyWorldContext(World);World->DestroyWorld(false);};
    auto* Client=GI->GetSubsystem<UACEClientSubsystem>();
    auto* Plugins=GI->GetSubsystem<UACEPluginSubsystem>();
    auto Session=Client->GetSession();
    Session->State=EACESessionState::InWorld;
    Session->PlayerGuid=43;
    auto& Self=Session->WorldObjects.Add(43);
    Self.Guid=43;Self.Name=TEXT("Player");Self.Position.CellId=0x7D640014;
    Session->SetLocalPosition(Self.Position);
    const FVector Feet=Self.Position.ToUnrealLocation();
    const FVector Facing=FACEPosition::UnrealDirFromAceHeadingDegrees(Self.Position.GetAceHeadingDegrees());
    FACEWorldObject Monster;Monster.Guid=75;Monster.bHasPosition=true;Monster.ItemType=ACEItemType::Creature;
    Monster.ObjectDescriptionFlags=ACEObjectDescFlag::Attackable;Monster.Name=TEXT("Drudge Skulker");
    Monster.Position=Self.Position;Monster.Position.SetLocationFromUnreal(Feet+Facing*1000.);
    Session->WorldObjects.Add(75,Monster);
    if(FParse::Param(FCommandLine::Get(),TEXT("DecalSnapshotBenchmark")))
    {
        // Exercise a shared player under combat load. Force the one-second
        // character refresh each pass without sleeping or launching helper processes.
        FACEDecalHost Hosts[8];
        for(int32 Spell=1;Spell<=1200;++Spell)Session->KnownSpells.Add(Spell);
        for(auto& Host:Hosts)
        {
            Host.WorldEvents=true;Host.Player=43;
            Host.Update(*Client,*Plugins);Host.Pending.Reset();
        }
        int64 Chars=0;
        const double Start=FPlatformTime::Seconds();
        const int32 InitialHealth=Session->PlayerVitals.Health;
        for(int32 Round=0;Round<80;++Round)
        {
            Session->PlayerVitals.Health=InitialHealth+(Round%2);
            for(auto& Host:Hosts)
            {
                Host.NextSkills=1;Host.NextObjects=DBL_MAX;
                Host.Update(*Client,*Plugins);
                Chars+=Host.Pending.Len();Host.Pending.Reset();
            }
        }
        AddInfo(FString::Printf(TEXT("Decal character refresh: 8 hosts x 80 passes, 1200 spells: %.3f ms/pass, %lld protocol characters"),
            (FPlatformTime::Seconds()-Start)*1000/80,Chars));
        Session->PlayerVitals.Health=InitialHealth;Session->KnownSpells.Reset();
    }
    {
        auto Sample=MakeShared<FACESession>();
        auto& V=Sample->PlayerVitals;
        V.DescriptionVectorHeader=1;V.DescriptionAttributeMask=0x41;
        V.StrengthRanks=3;V.StrengthStart=10;V.StrengthXpSpent=32;
        V.HealthRanks=2;V.HealthStart=11;V.HealthXpSpent=33;V.Health=100;
        Sample->CharacterOptions1=0x80010000u;Sample->CharacterOptions2=0x80000001u;Sample->SpellbookFilters=0x33;
        Sample->ShortcutObjects={0,0,99};Sample->DesiredComponents.Add(7,42);
        Sample->SpellBars.SetNum(8);Sample->SpellBars[0]={700,0,0};
        // These same payloads are read by RegisteredFixture compiled against the retail SDK.
        TestEqual(TEXT("Late login retains attribute masks, ranks, creation values and current vitals"),
            ACEDecalData::CharacterVectors(*Sample),FString(TEXT("LOGINVECTORS\tAQAAAAEAAABBAAAAAwAAAAoAAAAgAAAAAgAAAAsAAAAhAAAAZAAAAA==\n")));
        TestEqual(TEXT("Late login retains both options, filters, shortcuts, spell bars and component quantities"),
            ACEDecalData::CharacterOptions(*Sample),FString(TEXT("LOGINOPTIONS\taQQAAAAAAYABAAAAAgAAAGMAAAAAAAAAAQAAALwCAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAQAAAQcAAAAqAAAAMwAAAAEAAIA=\n")));
    }
    {
        FACEDecalHost Other;
        Other.Player=43;Other.Ready=Other.WorldEvents=true;
        Other.WantsWire=true;
        FACEBinaryWriter ServerInfo;ServerInfo.WriteUInt32(ACEOpcode::ServerName);ServerInfo.WriteInt32(1234);ServerInfo.WriteInt32(-1);ServerInfo.WriteString16L(TEXT("TestWorld"));
        Session->ReceiveGameMessage(ServerInfo.GetData(),FPlatformTime::Seconds());
        FACEBinaryWriter AllegiancePacket;
        AllegiancePacket.WriteUInt32(ACEOpcode::GameEvent);AllegiancePacket.WriteUInt32(43);
        AllegiancePacket.WriteUInt32(1);AllegiancePacket.WriteUInt32(ACEGameEvent::AllegianceUpdate);
        // Empty version-zero hierarchy, received before the plugin subscribed.
        for(int32 Index=0;Index<4;++Index)AllegiancePacket.WriteUInt32(0);
        Session->ReceiveGameMessage(AllegiancePacket.GetData(),FPlatformTime::Seconds());
        Session->DispatchReadyGameEvent();
        TestTrue(TEXT("Session retains the accepted allegiance packet"),Session->GetLastAllegianceMessage()==AllegiancePacket.GetData());
        Session->PlayerVitals.EffectiveAllegianceRank=7;
        Session->CharacterOptions1=0x80010000u;
        Other.Update(*Client,*Plugins);
        Other.DrainWire();
        TestTrue(TEXT("Late plugin receives the original allegiance event"),Other.Pending.Contains(
            TEXT("WIRE\t1\t1\t")+FBase64::Encode(AllegiancePacket.GetData())+TEXT("\n")));
        TArray<FString> CharacterFields;Other.LastState.ParseIntoArray(CharacterFields,TEXT("\t"),false);
        TestTrue(TEXT("Non-vTank snapshots include rank and the unsigned option word"),CharacterFields.IsValidIndex(39)&&
            CharacterFields[37]==TEXT("7")&&CharacterFields[38]==TEXT("2147549184")&&CharacterFields[39]==TEXT("0"));
        TestTrue(TEXT("MagTools receives the server's connection count"),Other.Pending.Contains(TEXT("POPULATION\t1234\n")));
        TestTrue(TEXT("Non-vTank login receives the spellbook and enchantments"),Other.Pending.Contains(TEXT("BOOK"))&&Other.Pending.Contains(TEXT("AURAS\t")));
        Session->KnownSpells.Add(27);
        Session->PlayerVitals.TemplateName=TEXT("Warrior");
        Session->ShortcutObjects.SetNumZeroed(FACESession::NumItemShortcuts);
        Session->ShortcutObjects.Last()=-123;
        Other.Pending.Reset();Other.NextSkills=1;Other.Update(*Client,*Plugins);
        TestTrue(TEXT("Learning a spell updates an otherwise unchanged character"),Other.Pending.Contains(TEXT("BOOK\t27\n")));
        TestTrue(TEXT("Character template and the last item shortcut reach the managed host"),
            Other.Pending.Contains(TEXT("CHARCLASS\tV2Fycmlvcg==\n"))&&Other.Pending.Contains(TEXT("SHORTCUTS\t"))&&Other.Pending.Contains(TEXT("\t-123\n")));
        ++Session->PlayerVitals.Health;
        Other.Pending.Reset();Other.NextSkills=1;Other.Update(*Client,*Plugins);
        TestTrue(TEXT("A vital update sends the current value without replaying the spellbook"),
            Other.Pending.Contains(TEXT("VITALDETAIL\t2\t"))&&!Other.Pending.Contains(TEXT("BOOK"))&&!Other.Pending.Contains(TEXT("SHORTCUTS")));
        --Session->PlayerVitals.Health;
        Session->KnownSpells.Reset();
        Other.Pending.Reset();Other.NextSkills=1;Other.Update(*Client,*Plugins);
        TestTrue(TEXT("Removing the last spell sends an empty spellbook"),Other.Pending.Contains(TEXT("BOOK\n")));
        Other.Pending.Reset();
        FACEBinaryWriter Death;Death.WriteString16L(TEXT("The drudge defeated you."));
        FACEBinaryReader Victim(Death.GetData());Session->HandleCombatVictimNotification(Victim);
        TestEqual(TEXT("The server victim notification reaches the Decal host"),Other.Pending,TEXT("DEATH\t")+FBase64::Encode(FString(TEXT("The drudge defeated you.")))+TEXT("\n"));
        FACEAppraisalInfo Armor;Armor.ObjectGuid=99;Armor.bSuccess=true;
        Armor.ReceivedUnixSeconds=1700000000;
        Armor.Int64Properties.Add(4,0xfffffffffffffffeULL);
        Armor.DataIdProperties.Add(8,0x6000100u);
        Armor.ArmorResistances={1,2,3,4,5,6,7,8};
        Other.Appraisal(Armor);
        TestTrue(TEXT("Appraisal keeps qwords, resource IDs and all eight armor protections"),
            Other.Pending.Contains(TEXT("\tQ4\t18446744073709551614"))&&Other.Pending.Contains(TEXT("\tR8\t100663552"))&&
            Other.Pending.Contains(TEXT("\tH0\t1:2:3:4:5:6:7:8")));
        TestTrue(TEXT("Cached identification retains the server reply's receipt time"),Other.Pending.Contains(TEXT("\tT0\t1700000000\n")));
        Other.WantsIdCompletion=true;
        Client->SendIdentifyObject(Armor.ObjectGuid);
        Other.Pending.Reset();
        Other.DrainWire();
        FString IdentifyWire=Other.Pending.TrimEnd();
        TArray<uint8> IdentifyBytes;
        TestTrue(TEXT("Manual appraisal also reaches raw client dispatch with the inspected object"),
            IdentifyWire.RemoveFromStart(TEXT("WIRE\t0\t1\t")) && FBase64::Decode(IdentifyWire,IdentifyBytes) &&
            IdentifyBytes.Num()==16 && IdentifyBytes[8]==ACEGameAction::IdentifyObject && IdentifyBytes[12]==Armor.ObjectGuid);
        Other.Pending.Reset();
        Other.OnAppraisal(Armor,Client);
        TestTrue(TEXT("Manual appraisal completes the user ID request"),Other.Pending.Contains(TEXT("IDCOMPLETE\t99\t1\n")));
        Other.Pending.Reset();
        Other.OnAppraisal(Armor,Client);
        TestTrue(TEXT("A second response for the same object is a background completion"),Other.Pending.Contains(TEXT("IDCOMPLETE\t99\t0\n")));
        FACEWorldObject Depleted;Depleted.ItemCurrentMana=0;Depleted.ItemMaximumMana=-2;
        Armor.IntProperties.Add(107,50);Armor.IntProperties.Add(108,100);
        Other.Pending.Reset();Other.Appraisal(Armor,&Depleted);
        TestTrue(TEXT("Late plugin receives the latest known mana and explicit absence"),
            Other.Pending.Contains(TEXT("\tI107\t0\t"))&&!Other.Pending.Contains(TEXT("\tI107\t50"))&&!Other.Pending.Contains(TEXT("\tI108\t")));
        Session->OpenVendorGuid=55;
        auto& StockItem=Session->VendorMerchandise.AddDefaulted_GetRef();
        StockItem.Guid=200;StockItem.Name=TEXT("Lead Scarab");
        Other.Pending.Reset();Other.Update(*Client,*Plugins);
        TestTrue(TEXT("A world plugin receives the vendor's stock regardless of its command name"),
            Other.Pending.Contains(TEXT("VENDOR\t55\t"))&&Other.Pending.Contains(TEXT("STOCK\t200\t"))&&Other.Pending.Contains(TEXT("ENDVENDOR\n")));
        Other.Pending.Reset();Other.Update(*Client,*Plugins);
        TestFalse(TEXT("Unchanged vendor stock is not sent a second time"),Other.Pending.Contains(TEXT("STOCK\t")));
        Session->OpenVendorGuid=0;Session->VendorMerchandise.Reset();
        Other.Update(*Client,*Plugins);
        Other.Pending.Reset();
        Session->SendFellowshipUpdateRequest(true);
        FACEBinaryWriter Packet;Packet.WriteUInt32(0xbeef1234);Packet.WriteUInt32(0x12345678);
        Session->ReceiveGameMessage(Packet.GetData(),FPlatformTime::Seconds());
        Other.DrainWire();
        TArray<FString> Lines;
        Other.Pending.ParseIntoArrayLines(Lines);
        if(TestEqual(TEXT("One client action and one inbound world message"),Lines.Num(),2))
        {
            TArray<uint8> Bytes;
            const bool Action=Lines[0].RemoveFromStart(TEXT("WIRE\t0\t1\t"))&&FBase64::Decode(Lines[0],Bytes);
            TestTrue(TEXT("Panel subscription arrives with its original opcode, action and byte 12"),
                Action && Bytes.Num()==16 && Bytes[0]==0xb1 && Bytes[1]==0xf7 && Bytes[8]==0xa6 && Bytes[12]==1);
            TestEqual(TEXT("Unknown server messages preserve their bytes"),Lines[1],TEXT("WIRE\t1\t1\t")+FBase64::Encode(Packet.GetData()));
        }
        Session->PlayerVitals.QualityDataIds.Add(8,0x06000002);
        Session->PlayerVitals.QualityInstanceIds.Add(9,99);
        Session->PlayerPositionQualities.Add(10,Self.Position);
        const uint32 Removed[]={ACEOpcode::PrivateRemovePropertyDataID,ACEOpcode::PublicRemoveInstanceId,ACEOpcode::PrivateRemovePosition};
        for(int32 Index=0;Index<3;++Index)
        {
            FACEBinaryWriter Removal;Removal.WriteUInt32(Removed[Index]);Removal.WriteUInt8(3);
            if(Index==1)Removal.WriteInt32(43);
            Removal.WriteInt32(8+Index);
            Session->ReceiveGameMessage(Removal.GetData(),FPlatformTime::Seconds());
        }
        TestTrue(TEXT("A late-started plugin cannot receive removed login qualities"),
            !Session->PlayerVitals.QualityDataIds.Contains(8)&&!Session->PlayerVitals.QualityInstanceIds.Contains(9)&&!Session->PlayerPositionQualities.Contains(10));
        Other.Pending.Reset();Other.WireQueue.Empty();Other.WireBytes=0;
        Other.Entering=true;
        Other.QueueWire(true,Packet.GetData());
        Other.DrainWire();
        TestTrue(TEXT("Buffer live messages while the initial object snapshot is being sent"),Other.Pending.IsEmpty()&&Other.WireBytes==Packet.GetData().Num());
        Other.Entering=false;Other.DrainWire();
        TestEqual(TEXT("Replay buffered bytes after completing initialization"),Other.Pending,TEXT("WIRE\t1\t1\t")+FBase64::Encode(Packet.GetData())+TEXT("\n"));
    }
    FACEDecalHost Host;Host.Command=TEXT("vt");Host.Player=43;Host.Ready=Host.WorldEvents=true;Host.Server=Client->GetServerName();
    Host.Update(*Client,*Plugins);
    Host.Pending.Reset();
    Host.Objects(*Client,*Plugins,Self.Position);
    FACEPosition Approached=Self.Position;
    Approached.SetLocationFromUnreal(Feet+Facing*510.);
    Host.Pending.Reset();
    Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("A local approach between server packets publishes a lightweight updated player position"),Host.Pending.Contains(TEXT("POSITION\t43\t")));
    TestTrue(TEXT("The Decal player is now 4.9 m from the stationary monster"),
        FMath::IsNearlyEqual(FVector::Distance(Host.SentPositions.FindChecked(43).ToUnrealLocation(),Monster.Position.ToUnrealLocation()),490.,.01));
    Host.Pending.Reset();
    Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("Stationary poses do not repeat on each scan"),Host.Pending.IsEmpty());
    {
        FACEDecalHost Observer;
        Observer.WantsOrientation=true;
        Observer.SentPositions.Add(43,Approached);
        FACEPosition Turned=Approached;
        Turned.RotationW=0;
        Turned.RotationXYZ=FVector(0,0,1);
        Observer.UpdatePose(43,Turned);
        TestTrue(TEXT("Quaternion is sent on a turn in place"),Observer.Pending.EndsWith(TEXT("\t0\t0\t0\t1\n")));
        Observer.Pending.Reset();
        Observer.UpdatePose(43,Turned);
        TestTrue(TEXT("An unchanged rotation is silent"),Observer.Pending.IsEmpty());
    }
    {
        FACEWorldObject Tool;Tool.Guid=181;Tool.Name=TEXT("Fixture kit");Tool.ItemType=ACEItemType::Misc;
        Tool.ObjectDescriptionFlags=0x10000;Tool.CreateFlags1=0x80d30;
        Tool.ItemUseable=0x000A0008;Tool.TargetType=16;Tool.AmmoType=4;Tool.UseRadius=2.5f;
        Tool.Structure=3;Tool.MaxStructure=10;Tool.ContainerId=43;
        Session->WorldObjects.Add(Tool.Guid,Tool);
        Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
        TestTrue(TEXT("A healing kit retains its SDK class"),Host.Pending.Contains(TEXT("\t29\t43\t")));
        TestTrue(TEXT("Item activation flags and target category stay distinct"),
            Host.Pending.Contains(TEXT("\t218103843\t655368\t218103826\t16\t")));
        TestTrue(TEXT("Ammunition type, remaining uses and range reach the host"),
            Host.Pending.Contains(TEXT("\t218103825\t4\t"))&&Host.Pending.Contains(TEXT("\t92\t3\t91\t10\t"))&&Host.Pending.Contains(TEXT("\tRADIUS\t2.5\t")));
        Session->WorldObjects[Tool.Guid].Structure=0;
        Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
        TestTrue(TEXT("Using the last charge republishes a present zero"),Host.Pending.Contains(TEXT("\t92\t0\t")));
        Session->WorldObjects.Remove(Tool.Guid);
    }

    float Forward=0,Turn=0;bool Running=false;
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t5\t0"));
    TestFalse(TEXT("Server-owned movement temporarily pauses held keys"),Host.ApplyMovementKeys(false,Forward,Turn,Running,true));
    TestTrue(TEXT("Original vTank forward and shift walk"),Host.ApplyMovementKeys(false,Forward,Turn,Running)&&Forward==1&&!Running);
    TestFalse(TEXT("Manual movement cancels held plugin input"),Host.ApplyMovementKeys(true,Forward,Turn,Running));
    TestFalse(TEXT("Held keys stay canceled after manual input ends"),Host.ApplyMovementKeys(false,Forward,Turn,Running));
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t0\t0"));
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t2\t0"));
    TestTrue(TEXT("A new vTank autorun request drives the client"),Host.ApplyMovementKeys(false,Forward,Turn,Running)&&Running);
    Host.MovementUntil=0;
    TestFalse(TEXT("An unresponsive companion releases movement"),Host.ApplyMovementKeys(false,Forward,Turn,Running));
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t0\t0"));
    Forward=Turn=0.f;
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t8\t0"));
    TestTrue(TEXT("vTank can turn left in place before approaching"),Host.ApplyMovementKeys(false,Forward,Turn,Running)&&Turn==-1.f&&Forward==0.f);
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t17\t0"));
    TestTrue(TEXT("vTank can move forward while turning right"),Host.ApplyMovementKeys(false,Forward,Turn,Running)&&Turn==1.f&&Forward==1.f);
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t10\t0\t302360"));
    if(!TestTrue(TEXT("The route bearing accompanies the held keys"),Host.MovementBearing.IsSet()))return false;
    float Heading=310.f;
    for(int32 Frame=0;Frame<30;++Frame)
    {
        Forward=Turn=0;
        Host.ApplyMovementKeys(false,Forward,Turn,Running);
        Heading+=ACERetailTurn::LimitKeyTurn(Turn,Heading,*Host.MovementBearing,2.15f)*2.15f;
    }
    TestTrue(TEXT("A delayed key-up holds the Waterfall bearing while still running"),
        FMath::IsNearlyEqual(Heading,302.36f,.001f)&&Forward==1.f&&Running);
    TestEqual(TEXT("A stale right key cannot turn away from the waypoint"),ACERetailTurn::LimitKeyTurn(1,304,302,2),0.f);
    Heading=270.7f;
    for(int32 Frame=0;Frame<500;++Frame)
        Heading+=ACERetailTurn::LimitKeyTurn(-1,Heading,90.384f,.4f)*.4f;
    TestTrue(TEXT("Original vTank's left key reaches the Red Rat Cave waypoint from nearly opposite"),
        FMath::IsNearlyEqual(Heading,90.384f,.001f));
    TestEqual(TEXT("Right turn crosses compass north"),ACERetailTurn::LimitKeyTurn(1,359,1,4),.5f);
    TestEqual(TEXT("Left turn crosses compass north"),ACERetailTurn::LimitKeyTurn(-1,1,359,4),-.5f);
    Host.Action(*Client,TEXT("ACTION\t43\tLOCOMOTION\t0\t0"));
    TestFalse(TEXT("Releasing the route keys clears the bearing"),Host.MovementBearing.IsSet());
    Host.Pending.Reset();
    auto* Sockets=ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    auto Address=Sockets->CreateInternetAddr();bool Valid=false;
    Address->SetIp(TEXT("127.0.0.1"),Valid);Address->SetPort(0);
    auto* Receiver=Sockets->CreateSocket(NAME_DGram,TEXT("Decal health receiver"),false);
    if(!TestNotNull(TEXT("Loopback receiver"),Receiver))return false;
    ON_SCOPE_EXIT{Receiver->Close();Sockets->DestroySocket(Receiver);};
    if(!TestTrue(TEXT("Bind receiver"),Valid&&Receiver->Bind(*Address)))return false;
    Receiver->GetAddress(*Address);
    Session->SocketC2S=Sockets->CreateSocket(NAME_DGram,TEXT("Decal health sender"),false);
    if(!TestNotNull(TEXT("Loopback sender"),Session->SocketC2S))return false;
    ON_SCOPE_EXIT{Session->SocketC2S->Close();Sockets->DestroySocket(Session->SocketC2S);Session->SocketC2S=nullptr;};
    Session->ServerC2SAddr=Address;Session->IssacClient=MakeUnique<FACEIsaac>(123u);
    Host.Action(*Client,TEXT("ACTION\t43\tQUERYHEALTH\t75\t0"));
    int32 Queries=0;
    for(const auto& Packet:Session->CachedC2SPackets)
    {
        FACEBinaryReader R(Packet.Value.Payload);R.Skip(24);
        if(R.CanRead(8)&&R.ReadUInt32()==ACEGameAction::QueryHealth&&R.ReadUInt32()==75)++Queries;
    }
    TestEqual(TEXT("Original monster id sent in the ACE health request"),Queries,1);
    TestFalse(TEXT("Monitoring a monster does not select it in the UI"),Session->SelectedObject.bValid);
    FACEBinaryWriter Reply;Reply.WriteUInt32(75);Reply.WriteFloat(.5f);
    FACEBinaryReader R(Reply.GetData());Session->HandleUpdateHealth(R);
    TestEqual(TEXT("Unselected monster's server reply forwarded"),Host.Pending,FString(TEXT("HEALTH\t75\t0.5\n")));

    Host.Pending.Reset();
    Session->WorldObjects[75].bHasPosition=false;
    FACEBinaryReader Stale(Reply.GetData());Session->HandleUpdateHealth(Stale);
    TestTrue(TEXT("A reply without a nearby positioned monster is ignored"),Host.Pending.IsEmpty());
    Session->WorldObjects[75].bHasPosition=true;

    auto Check=[&](bool Clear)
    {
        for(int32 Kind:{0,1,2,3})
        {
            Host.Pending.Reset();
            Host.Geometry(*Client,*Plugins,FString::Printf(TEXT("GEOMETRY\t43\t8\t%d\t%d\t2\t0.4\t0.7"),Kind,Kind?75:0));
            TestEqual(FString::Printf(TEXT("Geometry %d, clear %d"),Kind,int32(Clear)),Host.Pending,
                FString::Printf(TEXT("GEOMETRY\t8\t%d\n"),Clear?1:0));
        }
    };
    Check(true);
    auto* Wall=World->SpawnActor<AActor>();auto* Box=NewObject<UBoxComponent>(Wall);
    Wall->SetRootComponent(Box);Box->SetBoxExtent(FVector(45,45,300));
    Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);Box->SetCollisionResponseToAllChannels(ECR_Block);
    Box->RegisterComponent();Wall->SetActorLocation(Feet+Facing*180.+FVector(0,0,100));
    Check(false);
    auto* PC=World->SpawnActor<AACEPlayerController>();
    auto* Local=NewObject<ULocalPlayer>(GEngine);
    GI->AddLocalPlayer(Local,FPlatformUserId::CreateFromInternalId(0));PC->SetPlayer(Local);PC->Client=Client;
    ON_SCOPE_EXIT{GI->RemoveLocalPlayer(Local);PC->Destroy();};
    FACEWorldObject Corpse;
    Corpse.Guid=76;Corpse.Name=TEXT("Corpse");Corpse.bHasPosition=true;Corpse.Position=Monster.Position;
    Corpse.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse|ACEObjectDescFlag::Openable;
    Corpse.UseRadius=.6f;Session->WorldObjects.Add(Corpse.Guid,Corpse);
    Host.Action(*Client,TEXT("ACTION\t43\tUSE\t76\t0"));
    TestTrue(TEXT("Decal corpse use starts the normal movement controller"),PC->IsUseApproachActive());
    TestEqual(TEXT("Corpse approach uses its authored radius"),PC->ServerMoveToDistance,Corpse.UseRadius);
    TestTrue(TEXT("Corpse use waits for a server reply"),Session->IsPendingWorldUse(Corpse.Guid));
    const auto Sequence=Session->NextGameActionSequence;
    Host.Action(*Client,TEXT("ACTION\t43\tUSE\t76\t0"));
    TestEqual(TEXT("Repeated corpse use sends no second action"),Session->NextGameActionSequence,Sequence);
    FACEBinaryWriter Done;Done.WriteUInt32(0);FACEBinaryReader DoneReader(Done.GetData());Session->HandleUseDone(DoneReader);

    // The hunt reached its target in peace with the caster still in the backpack.
    FACEWorldObject Baton;Baton.Guid=int32(0x8069A9B8u);Baton.Name=TEXT("Slashing Baton");
    Baton.ContainerId=43;Baton.ItemType=ACEItemType::Caster;Baton.ValidLocations=ACEEquipMask::Held;
    Baton.ItemUseable=0x00600004;Session->UpsertWorldObject(Baton);
    Session->PlayerVitals.CombatMode=ACECombatMode::NonCombat;
    const auto Action=[&](const TCHAR* Op,int32 Item,int32 Target)
    {
        Host.Action(*Client,FString::Printf(TEXT("ACTION\t43\t%s\t%d\t%d"),Op,Item,Target));
    };
    const auto ExpectPacket=[&](uint32 Opcode,TArray<uint32> Arguments)
    {
        uint32 Latest=0;
        for(const auto& Pair:Session->CachedC2SPackets)Latest=FMath::Max(Latest,Pair.Key);
        if(!TestTrue(TEXT("Combat action produced a packet"),Latest!=0))return;
        FACEBinaryReader Reader(Session->CachedC2SPackets[Latest].Payload);Reader.Skip(24);
        if(!TestTrue(TEXT("Combat packet has its arguments"),Reader.CanRead(4+4*Arguments.Num())))return;
        TestEqual(TEXT("Combat packet opcode"),Reader.ReadUInt32(),Opcode);
        for(uint32 Expected:Arguments)TestEqual(TEXT("Combat packet argument"),Reader.ReadUInt32(),Expected);
    };
    Action(TEXT("USE"),Baton.Guid,0);
    ExpectPacket(ACEGameAction::GetAndWieldItem,{uint32(Baton.Guid),uint32(ACEEquipMask::Held)});
    const auto EquipSequence=Session->NextGameActionSequence;
    Action(TEXT("USE"),Baton.Guid,0);
    TestEqual(TEXT("A retry while equipping the baton sends no activation"),Session->NextGameActionSequence,EquipSequence);
    FACEBinaryWriter Wield;Wield.WriteInt32(Baton.Guid);Wield.WriteInt32(ACEEquipMask::Held);
    FACEBinaryReader WieldReader(Wield.GetData());Session->HandleWieldItem(WieldReader);
    TestEqual(TEXT("Baton equipped on server acknowledgement"),Session->WorldObjects[Baton.Guid].WielderId,43);
    Action(TEXT("MODE"),ACECombatMode::Magic,0);
    ExpectPacket(ACEGameAction::ChangeCombatMode,{ACECombatMode::Magic});
    Action(TEXT("SELECT"),Monster.Guid,0);
    FString DatFolder;
    if(FParse::Value(FCommandLine::Get(),TEXT("RetailDatDir="),DatFolder))
    {
        auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
        if(!TestTrue(TEXT("Load retail spell definitions before casting"),Dat&&Dat->LoadDatDirectory(DatFolder)))return false;
        {
            FACEDecalHost Observer;
            FACEWorldObject Body=Monster;Body.SetupId=0x02000001;Body.Scale=1.5f;
            float Step,Height,Radius;uint32 Anim;
            if(!TestTrue(TEXT("Retail human setup height"),Dat->TryGetSetupPhysics(Body.SetupId,Step,Height,Radius,Anim)))return false;
            Observer.SyncObject(Body,Body.Position,*Plugins);
            TestTrue(TEXT("HUD receives scaled physical height"),Observer.Pending.Contains(FString::Printf(TEXT("\tHEIGHT\t%.9g\t"),Height*Body.Scale)));
            Observer.Pending.Reset();
            Observer.SyncObject(Body,Body.Position,*Plugins);
            TestTrue(TEXT("Unchanged height is not resent"),Observer.Pending.IsEmpty());
            Body.Scale=.75f;Observer.SyncObject(Body,Body.Position,*Plugins);
            TestTrue(TEXT("Rescaling invalidates the object header"),Observer.Pending.Contains(FString::Printf(TEXT("\tHEIGHT\t%.9g\t"),Height*Body.Scale)));
        }
        Session->KnownSpells.Add(27); // Flame Bolt I
        Action(TEXT("CAST"),27,Monster.Guid);
        ExpectPacket(ACEGameAction::CastTargetedSpell,{uint32(Monster.Guid),27});
    }
    const auto BeforeActivation=Session->NextGameActionSequence;
    Action(TEXT("ACTIVATE"),Baton.Guid,0);
    TestEqual(TEXT("A targeted activation without a recipient never uses a later selection"),Session->NextGameActionSequence,BeforeActivation);
    Action(TEXT("ACTIVATE"),Baton.Guid,Monster.Guid);
    ExpectPacket(ACEGameAction::UseWithTarget,{uint32(Baton.Guid),uint32(Monster.Guid)});
    FACEBinaryReader ActivationDone(Done.GetData());Session->HandleUseDone(ActivationDone);
    Action(TEXT("USE"),Baton.Guid,0);
    ExpectPacket(ACEGameAction::PutItemInContainer,{uint32(Baton.Guid),43});
    FACEBinaryWriter Stow;Stow.WriteInt32(Baton.Guid);Stow.WriteInt32(43);Stow.WriteInt32(0);Stow.WriteInt32(0);
    FACEBinaryReader StowReader(Stow.GetData());Session->HandleInventoryPutObjInContainer(StowReader);
    const auto Stowed=Session->NextGameActionSequence;
    Action(TEXT("ACTIVATE"),Baton.Guid,Monster.Guid);
    TestEqual(TEXT("Explicit activation requires the caster to be wielded"),Session->NextGameActionSequence,Stowed);

    Host.Actions=0;
    FACEWorldObject Stone;Stone.Guid=87;Stone.ItemType=ACEItemType::ManaStone;Stone.ContainerId=43;
    Stone.ItemUseable=0x000A0008;Stone.UiEffects=1;Session->UpsertWorldObject(Stone);
    Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("A filled stone includes its magic outline for a newly attached plugin"),Host.Pending.Contains(TEXT("\t218103824\t1\t")));
    Action(TEXT("SELECT"),Baton.Guid,0);
    Action(TEXT("ACTIVATE"),Stone.Guid,43);
    ExpectPacket(ACEGameAction::UseWithTarget,{uint32(Stone.Guid),43});
    FACEBinaryReader RechargeDone(Done.GetData());Session->HandleUseDone(RechargeDone);
    Stone.UiEffects=0;Stone.CreateFlags1|=0x80;Session->UpsertWorldObject(Stone);
    Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("An explicit empty outline clears the previous filled state"),Host.Pending.Contains(TEXT("\t218103824\t0\t")));
    Session->WorldObjects[Stone.Guid].UiEffects=1;
    Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("Changing just the magic outline republishes the filled stone"),Host.Pending.Contains(TEXT("\t218103824\t1\t")));
    Session->WorldObjects[Stone.Guid].UiEffects=0;
    Action(TEXT("APPLY"),Stone.Guid,Baton.Guid);
    ExpectPacket(ACEGameAction::UseWithTarget,{uint32(Stone.Guid),uint32(Baton.Guid)});
    FACEBinaryReader DrainDone(Done.GetData());Session->HandleUseDone(DrainDone);

    Host.Actions=0;
    for(int32 Hand:{0,1})
    {
        FACEWorldObject Blade;Blade.Guid=80+Hand;Blade.ItemType=ACEItemType::MeleeWeapon;
        Blade.ValidLocations=ACEEquipMask::MeleeWeapon;Blade.ContainerId=43;Session->UpsertWorldObject(Blade);
        const auto Slot=Hand==0?ACEEquipMask::MeleeWeapon:ACEEquipMask::Shield;
        Action(TEXT("WIELDHAND"),Blade.Guid,Hand);
        ExpectPacket(ACEGameAction::GetAndWieldItem,{uint32(Blade.Guid),uint32(Slot)});
        FACEBinaryWriter Equipped;Equipped.WriteInt32(Blade.Guid);Equipped.WriteInt32(int32(Slot));
        FACEBinaryReader EquipmentReader(Equipped.GetData());Session->HandleWieldItem(EquipmentReader);
    }
    Host.Actions=0;
    FACEWorldObject Figurine;
    Figurine.Guid=int32(0x80FD1C06u);Figurine.Name=TEXT("Clay Figurine");
    Figurine.ItemType=ACEItemType::Jewelry;Figurine.ItemUseable=1;Figurine.ContainerId=Corpse.Guid;
    Session->UpsertWorldObject(Figurine);
    const auto OpenCorpse=[&](bool HasFigurine)
    {
        FACEBinaryWriter W;W.WriteInt32(Corpse.Guid);W.WriteUInt32(HasFigurine?1:0);
        if(HasFigurine){W.WriteInt32(Figurine.Guid);W.WriteUInt32(0);}
        FACEBinaryReader Reader(W.GetData());Session->HandleViewContents(Reader);
    };
    Host.Pending.Reset();
    OpenCorpse(true);
    const FString FigurineRow=FString::Printf(TEXT("OBJECT\t%d\t"),Figurine.Guid);
    const int32 ItemAt=Host.Pending.Find(FigurineRow);
    const int32 OpenAt=Host.Pending.Find(FString::Printf(TEXT("LOOTOPEN\t76\t%d:0\n"),Figurine.Guid));
    TestTrue(TEXT("Already described loot is visible when the looter enumerates the opened corpse"),ItemAt>=0 && OpenAt>ItemAt);
    const auto OpenSequence=Session->NextGameActionSequence;
    Action(TEXT("USE"),Corpse.Guid,0);
    TestEqual(TEXT("A queued open cannot close a corpse with unexamined loot"),Session->NextGameActionSequence,OpenSequence);
    TestEqual(TEXT("The original looter still has access to the opened corpse"),Session->GetOpenExternalContainerGuid(),Corpse.Guid);
    {
        // The same item can also be announced before its description is received.
        const int32 LateId=int32(0x80F0E129u);
        FACEBinaryWriter Contents;Contents.WriteInt32(Corpse.Guid);Contents.WriteUInt32(2);
        Contents.WriteInt32(Figurine.Guid);Contents.WriteUInt32(0);Contents.WriteInt32(LateId);Contents.WriteUInt32(0);
        FACEBinaryReader ContentsReader(Contents.GetData());Session->HandleViewContents(ContentsReader);
        Host.Pending.Reset();
        FACEBinaryWriter View;View.WriteUInt32(ACEOpcode::GameEvent);View.WriteInt32(43);
        View.WriteUInt32(1);View.WriteUInt32(ACEGameEvent::ViewContents);View.WriteBytes(Contents.GetData());
        Host.QueueWire(true,View.GetData());
        FACEBinaryWriter Create;Create.WriteUInt32(ACEOpcode::ObjectCreate);Create.WriteInt32(LateId);
        Create.WriteUInt32(0x11);Create.WriteUInt32(0);Create.WriteUInt32(0);
        for(int32 I=0;I<ACEPhysicsTimeStamp::Count;++I)Create.WriteUInt16(1);
        Create.Align();Create.WriteUInt32(0);Create.WriteString16L(TEXT("Chicken"));
        Create.WriteUInt16(101);Create.WriteUInt16(0x11cb);Create.WriteUInt32(ACEItemType::Food);
        Create.WriteUInt32(0);Create.Align();
        const auto Wire=Session->OnWorldMessage.AddRaw(&Host,&FACEDecalHost::QueueWire);
        Session->ReceiveGameMessage(Create.GetData(),FPlatformTime::Seconds());
        Session->OnWorldMessage.Remove(Wire);
        Host.DrainWire();
        const FString LateRow=FString::Printf(TEXT("OBJECT\t%d\t%s\t6\t76\t"),LateId,*FBase64::Encode(FString(TEXT("Chicken"))));
        const int32 LateAt=Host.Pending.Find(LateRow);
        const int32 ViewAt=Host.Pending.Find(TEXT("WIRE\t1\t1\t")+FBase64::Encode(View.GetData()));
        const int32 CreateAt=Host.Pending.Find(TEXT("WIRE\t1\t1\t")+FBase64::Encode(Create.GetData()));
        TestTrue(TEXT("Late loot is absent during the original ViewContents and has its owner when CreateObject arrives"),
            ViewAt>=0 && LateAt>ViewAt && CreateAt>LateAt);
        Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
        TestFalse(TEXT("The periodic snapshot does not announce the loot again"),Host.Pending.Contains(LateRow));
    }
    Action(TEXT("USE"),Figurine.Guid,0);
    ExpectPacket(ACEGameAction::PutItemInContainer,{uint32(Figurine.Guid),43});
    TestEqual(TEXT("Loot remains in corpse before receipt"),Session->WorldObjects[Figurine.Guid].ContainerId,76);
    const auto PickupSequence=Session->NextGameActionSequence;
    Action(TEXT("USE"),Figurine.Guid,0);
    TestEqual(TEXT("Pending pickup cannot be sent twice"),Session->NextGameActionSequence,PickupSequence);
    {
        FACEWorldObject NextCorpse=Corpse;
        NextCorpse.Guid=int32(0x81083786u);NextCorpse.Name=TEXT("Corpse of Brown Rat");
        Host.Pending.Reset();
        Session->UpsertWorldObject(NextCorpse);
        TestTrue(TEXT("New corpse reaches WorldFilter before the periodic scan"),Host.Pending.StartsWith(
            FString::Printf(TEXT("OBJECT\t%d\t"),NextCorpse.Guid)));
        // IdentifyObjectResponse with the server's LongDesc. vTank reads this
        // property in the ID callback to decide whether it owns the kill.
        FACEBinaryWriter Assess;Assess.WriteUInt32(ACEOpcode::GameEvent);Assess.WriteInt32(43);
        Assess.WriteUInt32(2);Assess.WriteUInt32(ACEGameEvent::IdentifyObjectResponse);
        Assess.WriteInt32(NextCorpse.Guid);Assess.WriteUInt32(8);Assess.WriteUInt32(1);
        Assess.WriteUInt16(1);Assess.WriteUInt16(32);Assess.WriteUInt32(16);
        const FString KillCredit=TEXT("Killed by Player.");Assess.WriteString16L(KillCredit);
        const auto Wire=Session->OnWorldMessage.AddRaw(&Host,&FACEDecalHost::QueueWire);
        Session->ReceiveGameMessage(Assess.GetData(),FPlatformTime::Seconds());
        Session->DispatchReadyGameEvent();
        Session->OnWorldMessage.Remove(Wire);
        Host.DrainWire();
        const int32 CreditAt=Host.Pending.Find(TEXT("\tS16\t")+FBase64::Encode(KillCredit));
        TestTrue(TEXT("Kill credit is readable when the original appraisal callback fires"),
            CreditAt>=0&&Host.Pending.Find(TEXT("WIRE\t1\t1\t"))>CreditAt);
        Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
        TestFalse(TEXT("Polling does not repeat the corpse appraisal"),Host.Pending.Contains(TEXT("IDENT\t")));
        Action(TEXT("USE"),NextCorpse.Guid,0);
        TestEqual(TEXT("A pending pickup in the current corpse prevents switching corpses"),
            Session->NextGameActionSequence,PickupSequence);
        FACEWorldObject Gate;
        Gate.Guid=0x701D9005;Gate.Name=TEXT("Door");Gate.bHasPosition=true;Gate.Position=Corpse.Position;
        Gate.ObjectDescriptionFlags=ACEObjectDescFlag::Door|ACEObjectDescFlag::Stuck;
        Gate.UseRadius=1.8f;Gate.ItemUseable=1;
        Session->UpsertWorldObject(Gate);
        Host.Actions=0;
        Action(TEXT("USE"),Gate.Guid,0);
        TestEqual(TEXT("An inoperable gate sends no action or movement"),Session->NextGameActionSequence,PickupSequence);
        Gate.ItemUseable=0x20;
        Session->UpsertWorldObject(Gate);
        Action(TEXT("USE"),Gate.Guid,0);
        ExpectPacket(ACEGameAction::Use,{uint32(Gate.Guid)});
        TestTrue(TEXT("Door use and an unrelated pickup can await their own replies"),
            Session->IsPendingWorldUse(Gate.Guid)&&Session->IsInventoryTransferPending());
        const auto GateSequence=Session->NextGameActionSequence;
        Action(TEXT("USE"),Gate.Guid,0);
        TestEqual(TEXT("A gate awaiting UseDone is not toggled again"),Session->NextGameActionSequence,GateSequence);
        FACEBinaryReader GateDone(Done.GetData());Session->HandleUseDone(GateDone);
        TestTrue(TEXT("Door completion leaves the pickup pending"),Session->IsInventoryTransferPending());
        {
            TGuardValue<int32> ClosedCorpse(Session->OpenExternalContainerGuid,0);
            Action(TEXT("USE"),NextCorpse.Guid,0);
            ExpectPacket(ACEGameAction::Use,{uint32(NextCorpse.Guid)});
            TestTrue(TEXT("Once the prior corpse closes, its pickup receipt cannot block opening the next"),
                Session->IsPendingWorldUse(NextCorpse.Guid)&&Session->IsInventoryTransferPending());
            FACEBinaryReader CorpseDone(Done.GetData());Session->HandleUseDone(CorpseDone);
        }
    }
    Host.Pending.Reset();
    {
        TGuardValue<bool> EnableWire(Host.WantsWire,true);
        FACEBinaryWriter Receipt;Receipt.WriteUInt32(ACEOpcode::GameEvent);Receipt.WriteInt32(43);
        Receipt.WriteUInt32(3);Receipt.WriteUInt32(ACEGameEvent::InventoryPutObjInContainer);
        Receipt.WriteInt32(Figurine.Guid);Receipt.WriteInt32(43);Receipt.WriteInt32(0);Receipt.WriteInt32(0);
        const auto Wire=Session->OnWorldMessage.AddRaw(&Host,&FACEDecalHost::QueueWire);
        Session->ReceiveGameMessage(Receipt.GetData(),FPlatformTime::Seconds());
        Session->DispatchReadyGameEvent();
        Session->OnWorldMessage.Remove(Wire);
        Host.Objects(*Client,*Plugins,Approached);
        Host.DrainWire();
        const int32 Begin=Host.Pending.Find(TEXT("STORAGEBEGIN\n"));
        const int32 Object=Host.Pending.Find(FString::Printf(TEXT("OBJECT\t%d\t"),Figurine.Guid));
        const int32 Ack=Host.Pending.Find(TEXT("WIRE\t1\t1\t"));
        TestTrue(TEXT("Inventory state and raw receipt arrive before the storage change notification"),
            Begin>=0&&Object>Begin&&Ack>Object&&Host.Pending.Find(TEXT("STORAGEEND\n"))>Ack);
    }
    TestEqual(TEXT("Acknowledged loot belongs to the player"),Session->WorldObjects[Figurine.Guid].ContainerId,43);
    TestFalse(TEXT("Inventory transfers never reopen the corpse"),Host.Pending.Contains(TEXT("LOOTOPEN")));
    TestFalse(TEXT("Pickup does not announce a main pack open"),Host.Pending.Contains(TEXT("PACKLIST\t43")));
    Host.Pending.Reset();Action(TEXT("USE"),Corpse.Guid,Corpse.Guid);
    ExpectPacket(ACEGameAction::NoLongerViewingContents,{76});
    const auto ClosedSequence=Session->NextGameActionSequence;
    Action(TEXT("USE"),Corpse.Guid,Corpse.Guid);
    TestEqual(TEXT("Repeated close from the original looter cannot reopen the same corpse"),
        Session->NextGameActionSequence,ClosedSequence);
    TestEqual(TEXT("Local close publishes exactly one corpse close"),Host.Pending,FString(TEXT("LOOTCLOSE\t76\n")));
    FACEBinaryWriter Close;Close.WriteInt32(Corpse.Guid);FACEBinaryReader CloseReader(Close.GetData());
    Session->HandleCloseGroundContainer(CloseReader);
    TestEqual(TEXT("Server acknowledgement does not duplicate close"),Host.Pending,FString(TEXT("LOOTCLOSE\t76\n")));
    Host.Pending.Reset();OpenCorpse(false);
    TestEqual(TEXT("Reopening an empty corpse reaches vTank"),Host.Pending,FString(TEXT("LOOTOPEN\t76\n")));
    PC->DatGameplayBinder=NewObject<UACEUIGameplayBinder>(PC);
    PC->DatGameplayBinder->Initialize(Client,nullptr,nullptr,PC);
    {
        FACEWorldObject Tool;Tool.Guid=7000;Tool.ContainerId=43;Tool.ItemType=0x20000000;
        Session->UpsertWorldObject(Tool);
        const auto Before=Session->NextGameActionSequence;
        Host.Actions=0;
        Action(TEXT("USE"),Tool.Guid,0);
        TArray<uint32> Expected={uint32(Tool.Guid),13u};
        for(int32 I=1;I<=14;++I)
        {
            FACEWorldObject Loot;Loot.Guid=Tool.Guid+I;Loot.ContainerId=43;Loot.MaterialType=10;
            Loot.ItemType=ACEItemType::Misc;
            if(I==14)Loot.ObjectDescriptionFlags|=ACEObjectDescFlag::Retained;
            Session->UpsertWorldObject(Loot);
            Action(TEXT("SALVAGEADD"),Loot.Guid,0);
            if(I<14)Expected.Insert(uint32(Loot.Guid),2);
        }
        Action(TEXT("SALVAGEADD"),Tool.Guid+1,0);
        TestEqual(TEXT("Opening the Ust and staging items use no server actions"),Session->NextGameActionSequence,Before);
        Action(TEXT("SALVAGE"),0,0);
        ExpectPacket(ACEGameAction::CreateTinkeringTool,Expected);
        const auto After=Session->NextGameActionSequence;
        Action(TEXT("SALVAGE"),0,0);
        TestEqual(TEXT("A second salvage submit cannot repeat the transaction"),Session->NextGameActionSequence,After);
    }
    Host.Actions=0;
    const auto MetaCommand=[&](const FString& Text,int32 Character=43)
    {
        Host.Action(*Client,FString::Printf(TEXT("ACTION\t%d\tCHATCOMMAND\t0\t0\t%s"),Character,*FBase64::Encode(Text)));
    };
    for(const FString Text:{TEXT("/mp"),TEXT("/s Turn in Clay Figurine"),TEXT("/f Fellowship check"),TEXT("/myquest AunRalirea")})
    {
        Session->CachedC2SPackets.Reset();
        MetaCommand(Text);
        if(!TestEqual(TEXT("One outgoing action per meta command"),Session->CachedC2SPackets.Num(),1))return false;
        FACEBinaryReader Packet(Session->CachedC2SPackets.CreateConstIterator().Value().Payload);
        Packet.Skip(24);
        if(Text==TEXT("/mp"))
        {
            TestEqual(TEXT("Marketplace uses the recall action"),Packet.ReadUInt32(),uint32(0x028D));
            continue;
        }
        const bool Fellow=Text.StartsWith(TEXT("/f "));
        TestEqual(TEXT("Meta uses typed chat's packet"),Packet.ReadUInt32(),uint32(Fellow?ACEGameAction::ChatChannel:ACEGameAction::Talk));
        if(Fellow)TestEqual(TEXT("Fellowship channel"),Packet.ReadUInt32(),uint32(ACEChatChannel::Fellow));
        const FString Expected=Text.StartsWith(TEXT("/myquest"))?TEXT("@myquest AunRalirea"):Text.Mid(3);
        TestEqual(TEXT("Command text arrives intact"),Packet.ReadString16L(),Expected);
    }
    Session->CachedC2SPackets.Reset();
    MetaCommand(TEXT("/mp"),44);MetaCommand(TEXT("/mp\n/s unintended"));MetaCommand(TEXT("plain text"));
    TestTrue(TEXT("Wrong character and malformed commands produce no packets"),Session->CachedC2SPackets.IsEmpty());
    {
        TGuardValue<FString> ChaosCommand(Host.Command,TEXT("ch"));
        Host.Actions=0;
        MetaCommand(TEXT("/f !portal"));
        if(!TestEqual(TEXT("ChaosHelper portal button sends one chat packet"),Session->CachedC2SPackets.Num(),1))return false;
        FACEBinaryReader Packet(Session->CachedC2SPackets.CreateConstIterator().Value().Payload);
        Packet.Skip(24);
        TestEqual(TEXT("ChaosHelper chat action"),Packet.ReadUInt32(),uint32(ACEGameAction::ChatChannel));
        TestEqual(TEXT("ChaosHelper fellowship recipient"),Packet.ReadUInt32(),uint32(ACEChatChannel::Fellow));
        TestEqual(TEXT("ChaosHelper button text"),Packet.ReadString16L(),FString(TEXT("!portal")));
        Session->CachedC2SPackets.Reset();
    }
    {
        TGuardValue<FString> NoPluginCommand(Host.Command,FString());
        TGuardValue<bool> Reporter(Host.IsVirindiReporter,true);
        TGuardValue<uint32> ListenOptions(Session->CharacterOptions1,~0u);
        TGuardValue<uint32> AllegianceRoom(Session->TurbineAllegianceChannel,0x4321u);
        const FString Report=TEXT("You've made 1,234 XP in 00:01:00.");
        Host.Actions=0;
        MetaCommand(TEXT("/a ")+Report);
        if(!TestEqual(TEXT("Reporter sends one allegiance report"),Session->CachedC2SPackets.Num(),1))return false;
        FACEBinaryReader Allegiance(Session->CachedC2SPackets.CreateConstIterator().Value().Payload);
        Allegiance.Skip(16);
        TestEqual(TEXT("Reporter uses Turbine chat for allegiance"),Allegiance.ReadUInt32(),uint32(ACEOpcode::TurbineChat));
        Allegiance.Skip(48);
        TestEqual(TEXT("Reporter uses the character's allegiance room"),Allegiance.ReadUInt32(),0x4321u);
        TestEqual(TEXT("Allegiance report text"),Allegiance.ReadPackedUnicode(),Report);
        Session->CachedC2SPackets.Reset();
        MetaCommand(TEXT("/f ")+Report);
        if(!TestEqual(TEXT("Reporter sends one fellowship report"),Session->CachedC2SPackets.Num(),1))return false;
        FACEBinaryReader Fellowship(Session->CachedC2SPackets.CreateConstIterator().Value().Payload);
        Fellowship.Skip(24);
        TestEqual(TEXT("Reporter fellowship chat action"),Fellowship.ReadUInt32(),uint32(ACEGameAction::ChatChannel));
        TestEqual(TEXT("Reporter fellowship recipient"),Fellowship.ReadUInt32(),uint32(ACEChatChannel::Fellow));
        TestEqual(TEXT("Fellowship report text"),Fellowship.ReadString16L(),Report);
        Session->CachedC2SPackets.Reset();
        Session->CharacterOptions1=0;
        MetaCommand(TEXT("/a ")+Report);
        MetaCommand(TEXT("/mp"));
        TestTrue(TEXT("Reporter respects allegiance opt-out and only sends its report commands"),Session->CachedC2SPackets.IsEmpty());
    }
    FACEWorldObject Arantah;
    Arantah.Guid=int32(0x81023257u);Arantah.Name=TEXT("Hea Arantah");Arantah.WeenieClassId=10978;
    Arantah.ItemType=ACEItemType::Creature;Arantah.bHasPosition=true;Arantah.Position=Monster.Position;
    Session->UpsertWorldObject(Arantah);
    Host.Actions=0;
    Action(TEXT("GIVE"),Figurine.Guid,Arantah.Guid);
    ExpectPacket(ACEGameAction::GiveObjectRequest,{uint32(Arantah.Guid),uint32(Figurine.Guid),1});
    TestEqual(TEXT("Gift stays in inventory pending the server receipt"),Session->WorldObjects[Figurine.Guid].ContainerId,43);
    FACEBinaryWriter RemoveGift;RemoveGift.WriteInt32(Figurine.Guid);
    FACEBinaryReader Receipt(RemoveGift.GetData());Session->HandleInventoryRemoveObject(Receipt);
    Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("Server removal of the gift reaches the meta inventory tracker"),
        Host.Pending.Contains(FString::Printf(TEXT("REMOVE\t%d\n"),Figurine.Guid)));
    FACEWorldObject Door;
    Door.Guid=78;Door.Name=TEXT("Door");Door.ObjectDescriptionFlags=ACEObjectDescFlag::Door;
    Door.PhysicsState=ACEPhysicsState::Ethereal;Door.bHasPhysicsTimestamps=true;
    Session->WorldObjects.Add(Door.Guid,Door);
    Host.Pending.Reset();Host.Objects(*Client,*Plugins,Approached);
    TestTrue(TEXT("Late-started host receives an already open door"),Host.Pending.Contains(TEXT("\tPHYSICS\t4\n")));
    auto SetDoorState=[&](uint16 Stamp,int32 State)
    {
        FACEBinaryWriter Data;Data.WriteInt32(Door.Guid);Data.WriteInt32(State);
        Data.WriteUInt16(0);Data.WriteUInt16(Stamp);
        FACEBinaryReader Input(Data.GetData());Session->HandleSetState(Input);
    };
    Host.Pending.Reset();SetDoorState(1,0);
    TestEqual(TEXT("Server close immediately reaches the host"),Host.Pending,FString(TEXT("PHYSICS\t78\t0\n")));
    Host.Pending.Reset();SetDoorState(2,ACEPhysicsState::Ethereal);SetDoorState(1,0);
    Host.Objects(*Client,*Plugins,Approached);
    TestEqual(TEXT("Stale closes and periodic refresh do not repeat or reverse the open"),Host.Pending,FString(TEXT("PHYSICS\t78\t4\n")));
    Host.Detach();Host.Pending.Reset();Session->OnObjectHealth.Broadcast(75,1.f);
    SetDoorState(3,0);
    TestTrue(TEXT("Detached host receives no stale replies"),Host.Pending.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalAppraisalBatchTest,"ACE.Plugins.Decal.InventoryAppraisals",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalAppraisalBatchTest::RunTest(const FString&)
{
    FACEDecalHost Host;
    for(int32 Id=1;Id<=29;++Id)Host.PendingAppraisals.Add(Id);
    TArray<int32> Sent;
    auto Send=[&Sent](int32 Id){Sent.Add(Id);};
    Host.FlushAppraisals(10.,Send);
    Host.FlushAppraisals(10.9,Send);
    TestEqual(TEXT("A single pack scan observes the per-second request limit"),Sent.Num(),12);
    Host.FlushAppraisals(11.,Send);
    Host.FlushAppraisals(12.,Send);
    TestEqual(TEXT("Every item is eventually requested"),Sent.Num(),29);
    for(int32 I=0;I<Sent.Num();++I)if(Sent[I]!=I+1)return false;
    return TestTrue(TEXT("Scan complete"),Host.PendingAppraisals.IsEmpty());
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalSavedStartTest,"ACE.Plugins.Decal.RememberStartedPlugins",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalSavedStartTest::RunTest(const FString&)
{
    const FString Directory=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("Automation/Decal")/FGuid::NewGuid().ToString());
    ON_SCOPE_EXIT{IFileManager::Get().DeleteDirectory(*Directory,false,true);};
    const FString File=TEXT("C:/Games/Test Folder/Plugin.dll");
    const FString Fingerprint=FString::ChrN(64,TEXT('A'));
    if(!RememberDecalStart(Directory,TEXT("registered"),File,TEXT("Example.Entry"),Fingerprint)||
       !RememberDecalStart(Directory,TEXT("browse"),File,TEXT(""),Fingerprint))return false;
    TArray<FString> Records=SavedDecalStarts(Directory);
    if(!TestEqual(TEXT("Both starts survive config reload"),Records.Num(),2))return false;
    for(const FString& Row:Records)
    {
        FString Id,Path,Type,Hash;
        if(!TestTrue(TEXT("Can restore saved start"),ReadDecalStart(Row,Id,Path,Type,Hash)))return false;
        TestEqual(TEXT("Path"),Path,File);TestEqual(TEXT("Content identity"),Hash,Fingerprint);
        TestEqual(TEXT("Entry type"),Type,Id==TEXT("browse")?FString():FString(TEXT("Example.Entry")));
    }
    ForgetDecalStart(Directory,TEXT("registered"));
    Records=SavedDecalStarts(Directory);
    return TestTrue(TEXT("Stop survives restart separately for each DLL"),Records.Num()==1&&Records[0].StartsWith(TEXT("browse=")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalBindingTest,"ACE.Plugins.Decal.HotkeyBindings",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalBindingTest::RunTest(const FString&)
{
    auto Owner=MakeShared<FACEDecalHost>(),Editor=MakeShared<FACEDecalHost>();
    TMap<FString,TSharedPtr<FACEDecalHost>> Hosts;
    Hosts.Add(TEXT("owner"),Owner);
    Hosts.Add(TEXT("editor"),Editor);
    Owner->Ready=Editor->Ready=Editor->KeyEditor=true;
    Owner->ProcessId=123;
    FString Registration=TEXT("KEYADD\t7\tUHJvYmU=\tQWN0aW9u\t\t65\t1");
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../TestOutput/Decal"));
    if(FParse::Param(FCommandLine::Get(),TEXT("TestDecalOriginalBars")))
    {
        if(!TestTrue(TEXT("Read original vTank hotkey"),FFileHelper::LoadFileToString(Registration,*(Root/TEXT("vtank-key.txt")))))return false;
        Registration.TrimEndInline();
    }
    Owner->ReceiveKey(Registration,Hosts);
    if(!TestEqual(TEXT("One named binding"),Owner->KeyBindings.Num(),1))return false;
    const int32 Key=Owner->KeyBindings.CreateConstIterator().Key();
    Editor->SyncKeyEditor(Hosts);
    const FString Token=FString::Printf(TEXT("123.%d"),Key);
    TestTrue(TEXT("Binding reaches editor"),Editor->Pending.StartsWith(TEXT("BIND\t")+Token+TEXT("\t")));
    if(FParse::Param(FCommandLine::Get(),TEXT("TestDecalOriginalBars")))
        TestTrue(TEXT("Save brokered binding for original editor"),FFileHelper::SaveStringToFile(Editor->Pending,*(Root/TEXT("brokered-key.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
    Owner->ReceiveKey(TEXT("KEYSET\t")+Token+TEXT("\t66"),Hosts);
    TestTrue(TEXT("Only editor can apply changes"),Owner->ChangedChords.IsEmpty());
    Editor->ReceiveKey(TEXT("KEYSET\t")+Token+TEXT("\t66"),Hosts);
    TestEqual(TEXT("Changed shortcut returned to owning plugin"),Owner->ChangedChords.FindRef(Key),66);
    Hosts.Remove(TEXT("owner"));
    Editor->Pending.Reset();
    Editor->NextKeySync=0;
    Editor->SyncKeyEditor(Hosts);
    TestEqual(TEXT("Closed plugin disappears from editor"),Editor->Pending,TEXT("UNBIND\t")+Token+TEXT("\n"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalTableTest,"ACE.Plugins.Decal.FileService",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalTableTest::RunTest(const FString&)
{
    FString Folder;
    if(!FParse::Value(FCommandLine::Get(),TEXT("RetailDatDir="),Folder))return true;
    auto* GI=NewObject<UGameInstance>();
    GI->Init();
    ON_SCOPE_EXIT{GI->Shutdown();};
    auto* Dat=GI->GetSubsystem<UACEDatSubsystem>();
    if(!TestTrue(TEXT("Open DAT for FileService"),Dat&&Dat->LoadDatDirectory(Folder)))return false;
    FACEDecalHost Host;
    Host.LoadingTables=true;
    FString Records;
    for(int32 Batch=0;Batch<100&&Host.LoadingTables;++Batch)
    {
        if(!Host.Tables(Dat))return false;
        TestTrue(TEXT("Table transfer stays bounded"),Host.Pending.Len()<65536);
        Records+=Host.Pending;
        Host.Pending.Reset();
    }
    TestTrue(TEXT("Completed table"),Records.EndsWith(TEXT("ENDTABLES\n")));
    TestTrue(TEXT("Includes components"),Records.Contains(TEXT("COMPONENT\t1\t")));
    TestTrue(TEXT("Includes Drudge species, Black Opal material and War Magic skill definition"),
        Records.Contains(TEXT("SPECIES\t3\tRHJ1ZGdl\n"))&&Records.Contains(TEXT("MATERIAL\t16\tQmxhY2sgT3BhbA==\n"))&&
        Records.Contains(TEXT("SKILLDEF\t34\tV2FyIE1hZ2lj\t")));
    TestTrue(TEXT("Includes spells outside the character spellbook"),Records.Contains(FBase64::Encode(FString(TEXT("Adja's Gift")))));
    if(FParse::Param(FCommandLine::Get(),TEXT("TestDecalTables")))
    {
        FString Dest=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()/TEXT("../TestOutput/Decal/tables.txt"));
        TestTrue(TEXT("Write private offline test input"),FFileHelper::SaveStringToFile(Records,*Dest,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
        auto* Portal=Dat->GetPortalDat();
        FString PaletteFixture;
        for(uint32 Id:Portal->GetFileIds(4))
        {
            TArray<uint8> Bytes;
            if(!Portal->ReadFile(Id,Bytes)||Bytes.Num()<28||!(Bytes[24]|Bytes[25]|Bytes[26]))continue;
            PaletteFixture=FString::Printf(TEXT("DATPATH\t%s\nCHECKPALETTE\t%u\t%s\n"),
                *FBase64::Encode(FPaths::ConvertRelativePathToFull(Portal->GetFilePath())),Id,*FBase64::Encode(Bytes));
            break;
        }
        TestTrue(TEXT("Export a non-black retail palette for the original DLL"),
            !PaletteFixture.IsEmpty()&&FFileHelper::SaveStringToFile(PaletteFixture,*(FPaths::GetPath(Dest)/TEXT("palette.txt")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEDecalPipeTest,"ACE.Plugins.Decal.Transport",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FACEDecalPipeTest::RunTest(const FString&)
{
    if(!FParse::Param(FCommandLine::Get(),TEXT("TestDecalTransport")))
    {
        AddInfo(TEXT("Run Test-Host.ps1, then pass -TestDecalTransport to opt into the SDK fixture process test."));
        return true;
    }
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
    const FString Fixtures=FPaths::ConvertRelativePathToFull(Root/TEXT("../TestOutput/Decal"));
    const FString Args=FString::Printf(TEXT("\"%s\" \"%s\""),*(Root/TEXT("Binaries/Win64/ACDecalHost.exe")),*(Fixtures/TEXT("ChatFixture.dll")));
    FACEDecalHost Host;
    if(!TestTrue(TEXT("Launch SDK test driver"),Host.Start(Fixtures/TEXT("Driver.exe"),Args,true)))return false;
    const FString Sample=TEXT("H\u00E9llo \u4F60\u597D");
    Host.Pending=TEXT("LOGIN\t43\tQWxpY2U=\tVGVzdA==\nCHAT\t3\t")+FBase64::Encode(Sample)+TEXT("\nLOGOFF\n");
    if(!TestTrue(TEXT("Queue client events"),Host.Flush()))return false;
    const double Deadline=FPlatformTime::Seconds()+10;
    while(FPlatformTime::Seconds()<Deadline)
    {
        Host.Incoming+=FPlatformProcess::ReadPipe(Host.Read);
        if(Host.Incoming.Contains(TEXT("TEXT\tbG9nb2Zm"))||!FPlatformProcess::IsProcRunning(Host.Process))break;
        FPlatformProcess::Sleep(.01f);
    }
    TestTrue(TEXT("Initialization handshake"),Host.Incoming.Contains(TEXT("READY")));
    TestTrue(TEXT("Chat round trip preserves UTF-8"),Host.Incoming.Contains(TEXT("TEXT\t")+FBase64::Encode(TEXT("3:")+Sample)));
    TestTrue(TEXT("Logoff delivered"),Host.Incoming.Contains(TEXT("TEXT\tbG9nb2Zm")));
    return true;
}
#endif
#endif
