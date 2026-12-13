#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACETestDatDirectory.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "HAL/FileManager.h"
#include "Engine/GameInstance.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Slate/WidgetRenderer.h"
#include "Widgets/SVirtualWindow.h"
#include "Input/HittestGrid.h"
#include "RenderingThread.h"
#include "ImageUtils.h"
#include "Components/TextBlock.h"
#include "Components/CanvasPanel.h"
#include "ACEDatSubsystem.h"
#include "ACEClientSubsystem.h"
#include "ACESession.h"
#include "UI/ACEUICanvasWidget.h"
#include "UI/ACEUIElementManager.h"
#include "UI/ACEUILayoutResolver.h"
#include "UI/ACEUIResourceResolver.h"
#include "UI/ACEUIGameplayBinder.h"
#include "UI/ACEAppraisalFormatting.h"
#include "UI/ACERetailTextBlock.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACECharacterTitlesTest, "ACE.RetailParity.CharacterTitles",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACECharacterTitlesTest::RunTest(const FString&)
{
    TGuardValue<uint64> FrameGuard(GFrameCounter,GFrameCounter);
    TGuardValue<FString> SettingsPath(GGameUserSettingsIni,FPaths::ProjectSavedDir()/TEXT("Automation/TitlePreferences.ini"));
    FConfigFile Preferences; Preferences.NoSave=true; GConfig->SetFile(GGameUserSettingsIni,&Preferences);
    auto* GI=NewObject<UGameInstance>();
    auto* Dat=NewObject<UACEDatSubsystem>(GI);
    if (!Dat->LoadDatDirectory(ACETestDatDirectory())) return false;
    auto* Resources=NewObject<UACEUIResourceResolver>(); Resources->Initialize(Dat);
    const TPair<uint32,const TCHAR*> ReportedTitles[] = {
        {1,TEXT("Adventurer")},{30,TEXT("Bugstomper")},{33,TEXT("Chain Breaker")},{43,TEXT("Deliverer")},
        {646,TEXT("Dereth's Elite")},{765,TEXT("Derethian Newbie")},{51,TEXT("Exterminator")},
        {58,TEXT("Gardener Weeder")},{860,TEXT("Gift Gopher")},{60,TEXT("Glenden Wood Militia")},
        {61,TEXT("Golden God")},{62,TEXT("Grave Robber")},{861,TEXT("Holiday Hero")},{86,TEXT("Lightbringer")},
        {859,TEXT("Loss Prevention")},{92,TEXT("Miner")},{94,TEXT("Morale Smasher")},{766,TEXT("Novice Wanderer")},
        {112,TEXT("Red Fury")},{116,TEXT("Resistance Fighter")},{117,TEXT("Resistance Recruit")},
        {133,TEXT("Soldier Slaughterer")},{142,TEXT("Timberman")},{144,TEXT("Trapper")},
        {435,TEXT("Tusker Blight")},{157,TEXT("Worker Obliterator")}
    };
    for (const auto& Title : ReportedTitles)
    {
        TestEqual(FString::Printf(TEXT("Retail title %u"),Title.Key),Resources->ResolveCharacterTitleName(Title.Key),FString(Title.Value));
        FACEAppraisalInfo Info; Info.bIsCreature=true;Info.StringProperties.Add(5,TEXT("War Mage"));Info.IntProperties.Add(261,Title.Key);
        TestEqual(TEXT("Character inspection uses the same retail title"),ACEAppraisalFormatting::CreatureHeadings(Info,Resources).Profession,FString(Title.Value));
    }
    TestTrue(TEXT("Unmapped IDs do not borrow another title"),Resources->ResolveCharacterTitleName(999999).IsEmpty());
    TestTrue(TEXT("No display title has no localized name"),Resources->ResolveCharacterTitleName(0).IsEmpty());

    auto* Manager=NewObject<UACEUIElementManager>(); Manager->Initialize();
    auto* Layout=NewObject<UACEUILayoutResolver>(); Layout->Initialize(Dat,Manager);
    if (!Layout->LoadLayout(0x21000005)) return false;
    auto* Canvas=NewObject<UACEUICanvasWidget>(); Canvas->Initialize();
    Canvas->InitializeCanvas(Manager); Canvas->SetResourceResolver(Resources);
    const auto Slate=Canvas->TakeWidget();
    auto* Client=NewObject<UACEClientSubsystem>(GI); Client->Session=MakeShared<FACESession>();
    auto& Session=*Client->Session; Session.State=EACESessionState::InWorld; Session.PlayerGuid=1234;
    auto* Binder=NewObject<UACEUIGameplayBinder>(); Binder->Initialize(Client,Manager,Canvas,nullptr);
    Canvas->SetGameplayBinder(Binder);
    ON_SCOPE_EXIT { Binder->Shutdown(); Canvas->SetGameplayBinder(nullptr); Manager->Shutdown(); Resources->Shutdown(); Dat->Deinitialize(); };
    FACEBinaryWriter Titles; Titles.WriteUInt32(1); Titles.WriteUInt32(86); Titles.WriteUInt32(UE_ARRAY_COUNT(ReportedTitles));
    for (int32 I=UE_ARRAY_COUNT(ReportedTitles)-1; I>=0; --I) Titles.WriteUInt32(ReportedTitles[I].Key);
    FACEBinaryReader TitlesReader(Titles.GetData()); Session.HandleCharacterTitle(TitlesReader);
    Binder->ShowPanelPage(TEXT("SkillManagementPanel_Field")); Binder->SyncSkillPanelTab(TEXT("CharacterTitlePage"));

    const FIntPoint ScreenSize(900,1000);
    Manager->ApplyEdgeAnchoredLayout(ScreenSize.X,ScreenSize.Y);
    const auto Panel=Manager->FindElementByName(TEXT("RootGameplay_FloatyPanel_Field"));
    if (!TestTrue(TEXT("Shared panel exists"),Panel.IsValid())) return false;
    const auto Origin=Panel->GetScreenOrigin();
    Panel->UserDragX+=10-Origin.X; Panel->UserDragY+=10-Origin.Y; Panel->RecomputeLayoutOffset();
    const FString ArtDirectory=FPaths::ProjectSavedDir()/TEXT("Automation/CharacterTitles");
    IFileManager::Get().MakeDirectory(*ArtDirectory,true);
    FWidgetRenderer Renderer(true,true);
    const auto Window=SNew(SVirtualWindow).Size(FVector2D(ScreenSize));
    Window->SetContent(Slate);
    FHittestGrid HitGrid;
    auto* Target=FWidgetRenderer::CreateTargetFor(FVector2D(ScreenSize),TF_Bilinear,true);
    TArray<FColor> Pixels;
    auto Draw=[&](const TCHAR* Name)
    {
        for (int32 Pass=0;Pass<4;++Pass)
        {
            ++GFrameCounter; Canvas->NativeTick(Canvas->GetCachedGeometry(),0.f); Binder->TickRefresh();
            Renderer.DrawWindow(Target,HitGrid,Window,1.f,FVector2D(ScreenSize),0.f); FlushRenderingCommands();
        }
        Target->GameThread_GetRenderTargetResource()->ReadPixels(Pixels);
        TArray64<uint8> PNG; FImageUtils::PNGCompressImageArray(ScreenSize.X,ScreenSize.Y,Pixels,PNG);
        FFileHelper::SaveArrayToFile(PNG,*(ArtDirectory/(FString(Name)+TEXT(".png"))));
    };
    auto Get=[&](const TCHAR* Name){return Manager->FindElementUnder(TEXT("CharacterTitlePage"),Name);};
    for (int32 Height : {780,372,860})
    {
        Panel->UserResizeH=Height-Panel->AuthoredHeight; UACEUIElementManager::ApplyFloatyResizeLayout(Panel);
        Draw(*FString::Printf(TEXT("Titles%d"),Height));
        TestEqual(TEXT("All reported earned titles remain available"),Binder->SortedTitleIds.Num(),26);
        for (int32 I=0;I<26;++I) TestEqual(TEXT("Sorted retail name keeps its server ID"),Binder->SortedTitleIds[I],int32(ReportedTitles[I].Key));
        const auto List=Get(TEXT("CharacterTitle_ListBox")),Bar=Get(TEXT("CharacterTitle_ListBox_Scrollbar")),Button=Get(TEXT("CharacterTitle_SetAsDisplayButton"));
        if (!TestTrue(TEXT("List, scrollbar and footer exist"),List && Bar && Button)) return false;
        const auto ListOrigin=List->GetScreenOrigin(),ButtonOrigin=Button->GetScreenOrigin();
        TestTrue(TEXT("List remains above footer"),ListOrigin.Y+List->Height<=ButtonOrigin.Y);
        TestTrue(TEXT("Footer remains inside the panel"),ButtonOrigin.Y+Button->Height<=Panel->GetScreenOrigin().Y+Panel->Height);
        TestEqual(TEXT("Scrollbar spans exactly the list height"),Bar->Height,List->Height);
        TestEqual(TEXT("Scrollbar starts at the list top"),Bar->GetScreenOrigin().Y,ListOrigin.Y);
        TestEqual(TEXT("Scrollbar is shown only when titles overflow"),Bar->bVisible,List->Height/24<26);
        TestFalse(TEXT("Heading divider never crosses list rows"),Get(TEXT("CharacterTitle_Spacer1"))->bVisible);
        TestEqual(TEXT("Available titles heading uses retail left alignment"),Cast<UACERetailTextBlock>(Binder->AttrFooterTitle)->GetTextJustification(),ETextJustify::Left);
        TestEqual(TEXT("Display title is centered"),Cast<UACERetailTextBlock>(Binder->TitleCurrentValue)->GetTextJustification(),ETextJustify::Center);
        auto CheckPainted=[&](UTextBlock* Label)
        {
            const FSlateRect Rect=Label->GetCachedGeometry().GetLayoutBoundingRect();
            int32 Lit=0;
            for(int32 Y=FMath::Max(0,int32(Rect.Top));Y<FMath::Min(ScreenSize.Y,int32(Rect.Bottom));++Y)
                for(int32 X=FMath::Max(0,int32(Rect.Left));X<FMath::Min(ScreenSize.X,int32(Rect.Right));++X)
                {const auto P=Pixels[Y*ScreenSize.X+X];if(P.R>180 && P.G>180 && P.B>180)++Lit;}
            TestTrue(TEXT("Title text is actually painted after resize"),Lit>10);
            if(Lit<=10)
            {
                AddInfo(FString::Printf(TEXT("Unpainted %s at %s"),*Label->GetText().ToString(),*Rect.ToString()));
                for(auto Node=Cast<UACERetailTextBlock>(Label)->GetRetailElement();Node;Node=Node->Parent.Pin())
                    AddInfo(FString::Printf(TEXT("Ancestor %s origin=%s size=%d,%d visible=%d"),*Node->ElementName,*Node->GetScreenOrigin().ToString(),Node->Width,Node->Height,int32(bool(Node->bVisible))));
            }
        };
        CheckPainted(Binder->TitleCurrentValue);CheckPainted(Binder->TitleRows[0]);
        TestEqual(TEXT("Current display title matches retail"),Binder->TitleCurrentValue->GetText().ToString(),FString(TEXT("Lightbringer")));
        for (int32 I=0;I<Binder->TitleRows.Num();++I)
            if (Binder->TitleRows[I]->GetVisibility()!=ESlateVisibility::Collapsed)
                TestTrue(TEXT("Visible title row stays inside list"),Binder->TitleRowElements[I]->GetScreenOrigin().Y>=ListOrigin.Y
                    && Binder->TitleRowElements[I]->GetScreenOrigin().Y+24<=ListOrigin.Y+List->Height);
        AddInfo(FString::Printf(TEXT("Panel %d: list y=%d h=%d footer y=%d h=%d"),Height,ListOrigin.Y,List->Height,ButtonOrigin.Y,Button->Height));
        if (Height==372)
        {
            TestTrue(TEXT("Wheel targeting includes the title scrollbar"),Binder->IsPointerOverStatList(FVector2D(Bar->GetScreenOrigin())+FVector2D(8,20)));
            Binder->ScrollStatList(-100);
            TestTrue(TEXT("Compact list can scroll"),Binder->TitleListScrollOffset>0);
            Binder->TitleListScrollOffset=1000; Binder->RefreshTitleOverlays(); Draw(TEXT("TitlesScrolledToEnd"));
            const int32 LastRow=FMath::Min(26,List->Height/24)-1;
            TestEqual(TEXT("Last earned title is reachable"),Binder->TitleRows[LastRow]->GetText().ToString(),FString(TEXT("Worker Obliterator")));
            Binder->TitleListScrollOffset=0;
        }
    }
    // Select a title whose ID was previously mislabeled, then inspect the actual wire payload.
    ISocketSubsystem* Sockets=ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
    auto Address=Sockets->CreateInternetAddr(); bool Valid=false; Address->SetIp(TEXT("127.0.0.1"),Valid); Address->SetPort(0);
    auto* Receiver=Sockets->CreateSocket(NAME_DGram,TEXT("Title test receiver"),false);
    if (!Receiver || !Receiver->Bind(*Address)) return false;
    Receiver->GetAddress(*Address);
    Session.SocketC2S=Sockets->CreateSocket(NAME_DGram,TEXT("Title test sender"),false); Session.ServerC2SAddr=Address; Session.IssacClient=MakeUnique<FACEIsaac>(123u);
    ON_SCOPE_EXIT { Session.SocketC2S->Close(); Sockets->DestroySocket(Session.SocketC2S); Session.SocketC2S=nullptr; Receiver->Close(); Sockets->DestroySocket(Receiver); };
    auto* Row=Binder->TitleRows[4].Get(); const auto& Geo=Row->GetCachedGeometry();
    TestTrue(TEXT("Clicking Dereth's Elite selects its visible row"),Binder->TryHandleOverlayClick(Canvas->GetElementLayer()->GetCachedGeometry().AbsoluteToLocal(Geo.LocalToAbsolute(Geo.GetLocalSize()*.5)),false));
    TestEqual(TEXT("Selection retains Dereth's Elite ID"),Binder->SelectedTitleId,646);
    const auto Button=Get(TEXT("CharacterTitle_SetAsDisplayButton"));
    const FVector2D Point=FVector2D(Button->GetScreenOrigin())+FVector2D(Button->Width,Button->Height)*.5;
    Manager->NotifyMouseDown(Point,FVector2D(ScreenSize),EKeys::LeftMouseButton); Manager->NotifyMouseUp(Point,FVector2D(ScreenSize),EKeys::LeftMouseButton);
    bool Sent=false;
    for (const auto& Packet:Session.CachedC2SPackets)
    { FACEBinaryReader R(Packet.Value.Payload);R.Skip(24);if(R.ReadUInt32()==ACEGameAction::TitleSet && R.ReadUInt32()==646)Sent=true; }
    TestTrue(TEXT("Set as Display Title sends the original server ID"),Sent);
    FACEBinaryWriter Update; Update.WriteUInt32(646);Update.WriteUInt32(1);
    FACEBinaryReader UpdateReader(Update.GetData());Session.HandleUpdateTitle(UpdateReader);Binder->RefreshTitleOverlays();
    TestEqual(TEXT("Server acknowledgement refreshes the current title"),Binder->TitleCurrentValue->GetText().ToString(),FString(TEXT("Dereth's Elite")));
    TestTrue(TEXT("Current display title is not submitted twice"),Button->bGhosted);

    // Full replacement, incremental award and unknown custom IDs must not retain another character's rows.
    FACEBinaryWriter Empty;Empty.WriteUInt32(1);Empty.WriteUInt32(0);Empty.WriteUInt32(0);
    FACEBinaryReader EmptyReader(Empty.GetData());Session.HandleCharacterTitle(EmptyReader);Binder->RefreshTitleOverlays();
    TestTrue(TEXT("Empty title table replaces the previous roster"),Binder->SortedTitleIds.IsEmpty());
    TestFalse(TEXT("Empty roster hides the scrollbar"),Get(TEXT("CharacterTitle_ListBox_Scrollbar"))->bVisible);
    TestTrue(TEXT("No hidden stale rows retain selection artwork"),!Binder->TitleRowElements.ContainsByPredicate([](const auto& Row){return Row->bVisible;}));
    TestTrue(TEXT("No title cannot be submitted"),Button->bGhosted);
    for (uint32 Id:{765u,999999u})
    {
        FACEBinaryWriter Award;Award.WriteUInt32(Id);Award.WriteUInt32(0);
        FACEBinaryReader AwardReader(Award.GetData());Session.HandleUpdateTitle(AwardReader);
    }
    Binder->RefreshTitleOverlays();
    TestEqual(TEXT("Incremental awards keep both known and custom IDs"),Binder->SortedTitleIds.Num(),2);
    TestEqual(TEXT("Known incremental title is localized"),Binder->TitleRows[0]->GetText().ToString(),FString(TEXT("Derethian Newbie")));
    TestEqual(TEXT("Unmapped custom title remains visible with its ID"),Binder->TitleRows[1]->GetText().ToString(),FString(TEXT("Unknown title (999999)")));
    return true;
}
#endif
