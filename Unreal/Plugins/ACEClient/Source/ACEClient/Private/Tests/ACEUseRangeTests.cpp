#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACERetailUseRange.h"
#include "ACEClientSubsystem.h"
#include "ACEPlayerController.h"
#include "ACESession.h"
#include "ACERetailSelection.h"
#include "Protocol/ACEBinaryWriter.h"
#include "ACEWorldEntityActor.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "UI/ACEUIGameplayBinder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEUseRangeTest,"ACE.RetailParity.UseRange",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEUseRangeTest::RunTest(const FString&)
{
    auto Gap=[](FVector Target,float TargetHeight=0.f,float Scale=1.f)
    { return ACERetailUseRange::CylinderDistance(FVector::ZeroVector,30*Scale,180*Scale,Target,25*Scale,TargetHeight*Scale); };
    TestEqual(TEXT("Level ground retains the authored cylinder radius gap"),Gap(FVector(100,0,0)),45.f);
    TestEqual(TEXT("Slope origins use full 3D distance even while cylinders overlap vertically"),Gap(FVector(80,0,60)),45.f);
    TestTrue(TEXT("A downhill corpse includes vertical separation below the player's feet"),
        FMath::IsNearlyEqual(Gap(FVector(80,0,-60)),75.f,.001f));
    TestEqual(TEXT("Target height removes vertical separation when cylinders overlap"),Gap(FVector(80,0,-60),80),45.f);
    TestTrue(TEXT("Targets directly below on another floor are not in reach"),Gap(FVector(0,0,-150))>150);
    TestTrue(TEXT("Overlap remains negative for negative portal use radii"),Gap(FVector(10,0,0),180)<0);
    TestEqual(TEXT("Large authored creature scales are not capped to ordinary human dimensions"),Gap(FVector(1000,0,0),180,10),450.f);
    TestTrue(TEXT("A downhill corpse outside use radius is not flattened into range"),Gap(FVector(80,0,-60))>60);
    const FVector Goal(1000,0,0);
    for (int32 FPS : {15, 30, 144})
    {
        ACERetailUseRange::FApproachProgress Blocked, Walking, Retreating;
        bool bStalled=false, bInterrupted=false;
        for (int32 Frame=0;Frame<=3*FPS;++Frame)
        {
            const float Jitter = Frame%2 ? .03f : 0.f;
            const float GapAc = 8.f - .4f*Frame/FPS + Jitter;
            bStalled |= Blocked.IsStalled(Goal,8.f+Jitter,1.f/FPS);
            bInterrupted |= Walking.IsStalled(Goal,GapAc,1.f/FPS);
            bInterrupted |= Retreating.IsStalled(Goal,-GapAc,1.f/FPS);
        }
        TestTrue(TEXT("Collision jitter cannot keep a blocked leg alive"),bStalled);
        TestFalse(TEXT("Sustained progress in either direction survives uneven steps"),bInterrupted);
        TestFalse(TEXT("A new target position starts a fresh progress sample"),
            Blocked.IsStalled(Goal+FVector(150,0,0),9.5f,.05f));
    }
    ACERetailUseRange::FApproachProgress Recovery;
    Recovery.IsStalled(Goal,5.f,0);
    TestFalse(TEXT("A slow interval leaves time for recovery"),Recovery.IsStalled(Goal,5.f,1.5f));
    TestFalse(TEXT("Exactly a quarter meter per second recovers"),Recovery.IsStalled(Goal,4.5f,.5f));
    TestFalse(TEXT("Recovered approach gets a fresh interval"),Recovery.IsStalled(Goal,4.5f,1.f));
    TestTrue(TEXT("A subsequent sustained blockage still cancels"),Recovery.IsStalled(Goal,4.5f,1.5f));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEPanelRangeTest, "ACE.RetailParity.PanelRange",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEPanelRangeTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    auto* PC = World->SpawnActor<AACEPlayerController>();
    auto* Client = NewObject<UACEClientSubsystem>(NewObject<UGameInstance>());
    auto* UI = NewObject<UACEUIGameplayBinder>();
    UI->Client = Client;
    UI->PlayerController = PC;
    PC->Client = Client;
    PC->PlayerSetupRadiusAc = .5f;
    Client->Session = MakeShared<FACESession>();
    auto& S = *Client->Session;
    S.State = EACESessionState::InWorld;
    S.PlayerGuid = 1;
    S.PlayerPosition.CellId = 0x12340100;
    S.PlayerPosition.Location = FVector(10, 10, 0);
    TArray<int32> Closed, Unviewed, Used;
    int32 EndTrades = 0;
    S.OnCloseGroundContainer.AddLambda([&](int32 Guid) { Closed.Add(Guid); });
    S.OnWorldMessage.AddLambda([&](bool Inbound, const TArray<uint8>& Payload)
    {
        FACEBinaryReader R(Payload);
        if (Inbound || !R.CanRead(12) || R.ReadUInt32() != ACEOpcode::GameAction) return;
        R.ReadUInt32();
        const uint32 Op = R.ReadUInt32();
        if (Op == ACEGameAction::NoLongerViewingContents && R.CanRead(4)) Unviewed.Add(R.ReadInt32());
        if (Op == ACEGameAction::Use && R.CanRead(4)) Used.Add(R.ReadInt32());
        if (Op == ACEGameAction::CloseTradeNegotiations) ++EndTrades;
    });
    ON_SCOPE_EXIT
    {
        S.OnWorldMessage.Clear();
        S.OnCloseGroundContainer.Clear();
        S.State = EACESessionState::Disconnected;
        UI->PlayerController = nullptr;
        PC->Client = nullptr;
        World->DestroyWorld(false);
    };
    // SetupId zero gives a .25 m target cylinder. Specify gaps between surfaces.
    auto Place = [&](int32 Guid, float Gap, float Radius)
    {
        auto& Obj = S.WorldObjects.FindOrAdd(Guid);
        Obj.Guid = Guid;
        Obj.UseRadius = Radius;
        Obj.bHasPosition = true;
        Obj.Position = S.PlayerPosition;
        Obj.Position.Location.X += Gap + .75;
    };
    auto Poll = [&]() { UI->TickObjectRangeChecks(UI->EnvRange.NextCheck + .01); };
    Place(2, .5f, .5f);
    S.OpenExternalContainerGuid = 2;
    UI->ShowExternalContainer(2);
    const double First = UI->EnvRange.NextCheck;
    PC->PredictedPose = S.PlayerPosition;
    PC->PredictedPose.Location.X -= .125;
    PC->bHavePredictedPose = true;
    UI->TickObjectRangeChecks(First);
    TestEqual(TEXT("No close before the first retail poll"), UI->OpenLootContainerGuid, 2);
    PC->bHavePredictedPose = false;
    UI->TickObjectRangeChecks(First + 2.);
    TestEqual(TEXT("Exact cylinder boundary stays open"), UI->OpenLootContainerGuid, 2);
    TestEqual(TEXT("Slow frames reschedule from actual poll"), UI->EnvRange.NextCheck, First + 3.);
    PC->bHavePredictedPose = true;
    Poll();
    TestEqual(TEXT("Locally walking past reach retires session loot"), S.OpenExternalContainerGuid, 0);
    UI->TickObjectRangeChecks(First + 10.);
    TestTrue(TEXT("One outgoing close and one plugin notification for the right corpse"),
        Unviewed == TArray<int32>{2} && Closed == TArray<int32>{2});
    PC->bHavePredictedPose = false;

    Place(3, .25f, 0.f);
    UI->ShowExternalContainer(2);
    UI->EnvRange.NextCheck = 1.;
    S.OpenExternalContainerGuid = 3;
    UI->ShowExternalContainer(3);
    UI->TickObjectRangeChecks(2.);
    UI->HandleExternalContainerClosed(2);
    TestEqual(TEXT("Old poll and late server close cannot close new loot"), UI->OpenLootContainerGuid, 3);
    Poll();
    TestEqual(TEXT("Zero use radius is not replaced by a default"), UI->OpenLootContainerGuid, 0);
    Place(4, 0.f, .5f);
    S.OpenVendorGuid = 4;
    UI->ShowVendorPanel(4);
    S.WorldObjects[4].Position.Location.Z -= 1.;
    Poll();
    TestEqual(TEXT("A vendor below the floor is out of reach"), S.OpenVendorGuid, 0);

    Place(5, 5.f, .1f);
    S.TradePartnerGuid = 5;
    UI->ShowTradePanel(5);
    Poll();
    TestTrue(TEXT("Trading uses five meters inclusive"), UI->bTradeOpen);
    Place(5, 5.125f, 50.f);
    S.TradePartnerGuid = 6;
    Poll();
    TestEqual(TEXT("A stale panel cannot cancel a new trade"), EndTrades, 0);
    S.TradePartnerGuid = 5;
    Poll();
    Poll();
    TestTrue(TEXT("Partner walking away ends negotiations once"), !UI->bTradeOpen && EndTrades == 1);

    Place(7, 9.f, .5f);
    UI->OpenHouseLord = 7;
    UI->EnvRange.Register(7, 9.f);
    Poll();
    TestEqual(TEXT("House offer survives up to nine meters"), UI->OpenHouseLord, 7);
    Place(7, 9.125f, .5f);
    Poll();
    TestEqual(TEXT("Leaving the lord closes the offer"), UI->OpenHouseLord, 0);

    auto OpenBook = [&](int32 Guid)
    {
        S.Book.bOpen = true;
        S.Book.BookGuid = Guid;
        UI->ActivePanelPage = TEXT("BookPanel_Field");
        UI->HandleBookChanged();
    };
    Place(8, .75f, .5f);
    OpenBook(8);
    const double BookDue = UI->BookRange.NextCheck;
    UI->HandleBookChanged();
    TestEqual(TEXT("Page updates do not postpone range exit"), UI->BookRange.NextCheck, BookDue);
    UI->TickObjectRangeChecks(BookDue + .01);
    TestFalse(TEXT("Leaving a ground book closes the reader"), S.Book.bOpen);
    OpenBook(8);
    S.WorldObjects[8].ContainerId = S.PlayerGuid;
    UI->TickObjectRangeChecks(UI->BookRange.NextCheck + .01);
    TestTrue(TEXT("Picking up a book drops its world range check"), S.Book.bOpen && !UI->BookRange.Guid);
    auto& Pack = S.WorldObjects.FindOrAdd(9);
    Pack.Guid = 9;
    Pack.ContainerId = S.PlayerGuid;
    Pack.ItemType = ACEItemType::Container;
    Pack.ItemsCapacity = 24;
    S.WorldObjects[8].ContainerId = 9;
    OpenBook(8);
    TestEqual(TEXT("Books inside carried packs are exempt"), UI->BookRange.Guid, 0);
    OpenBook(10);
    TestEqual(TEXT("Pages without world objects have no range handler"), UI->BookRange.Guid, 0);

    // CPlayerSystem::OnObjectRangeExit retains selection beyond radar while in view.
    World->AddController(PC);
    FVector Eye;
    FRotator Facing;
    PC->GetPlayerViewPoint(Eye, Facing);
    auto Select = [&](int32 Guid)
    {
        Client->SelectObject(Guid);
        UI->HandleSelectionChanged(S.GetSelectedObject());
    };
    auto CheckSelection = [&]() { UI->TickObjectRangeChecks(UI->SelectionRange.NextCheck + .01); };
    Place(11, 24.25f, .5f);
    auto* Target = World->SpawnActor<AACEWorldEntityActor>();
    Target->InitializeFromObject(S.WorldObjects[11], PC->WorldScale, false);
    Target->SetActorLocation(Eye - Facing.Vector() * 2500.);
    Select(11);
    TestEqual(TEXT("Indoor radar registration"), UI->SelectionRange.Radius, 25.f);
    S.WorldObjects[11].Position.Location.Z += 100.;
    CheckSelection();
    TestEqual(TEXT("Offscreen target exactly 25 m away ignores height"), S.GetSelectedObject().Guid, 11);
    Place(11, 24.5f, .5f);
    Target->SetActorLocation(Eye + Facing.Vector() * 2525.);
    CheckSelection();
    TestEqual(TEXT("Distant visible target remains selected"), S.GetSelectedObject().Guid, 11);
    Target->SetActorLocation(Eye - Facing.Vector() * 2525.);
    CheckSelection();
    TestEqual(TEXT("Leaving view beyond radar clears selection"), S.GetSelectedObject().Guid, 0);

    S.PlayerPosition.CellId = 0x12340001;
    Place(11, 74.25f, 0.f);
    Select(11);
    TestEqual(TEXT("Outdoor radar registration"), UI->SelectionRange.Radius, 75.f);
    CheckSelection();
    TestEqual(TEXT("Exactly 75 m away outdoors remains selected"), S.GetSelectedObject().Guid, 11);
    Place(11, 74.5f, 0.f);
    Target->SetActorLocation(Eye + Facing.Vector() * 7525.);
    Target->SetCellVisible(false);
    CheckSelection();
    TestEqual(TEXT("A portal-culled target outside radar loses selection"), S.GetSelectedObject().Guid, 0);
    Select(8);
    TestEqual(TEXT("An item in a carried pack never gets a radar check"), UI->SelectionRange.Guid, 0);

    // Test cross-category navigation against real session objects and wire updates.
    S.WorldObjects.Reset();
    S.TradePartnerGuid = 0;
    S.PlayerPosition.CellId = 0x12340100;
    auto Add = [&](int32 Guid, double X, bool Creature)
    {
        Place(Guid, X - .75, .5f);
        auto& Obj = S.WorldObjects[Guid];
        Obj.ItemType = Creature ? ACEItemType::Creature : ACEItemType::Misc;
        Obj.ObjectDescriptionFlags = Creature ? ACEObjectDescFlag::Attackable : 0;
        Obj.RadarBehavior = Creature ? ACERadarBehavior::ShowMovement : ACERadarBehavior::Undefined;
    };
    Add(20, 4, true);
    Add(21, 7, false);
    Add(22, 10, true);
    Add(-1, 10, true);
    Add(23, 13, false);
    Select(21);
    TestEqual(TEXT("Next monster starts from selected item's distance"), PC->FindNearbyTarget(true, 1), 22);
    TestEqual(TEXT("Previous monster starts from selected item's distance"), PC->FindNearbyTarget(true, -1), 20);
    Select(22);
    TestEqual(TEXT("Equal distances break ties by unsigned GUID"), PC->FindNearbyTarget(true, 1), -1);
    TestEqual(TEXT("Next item continues past the current monster"), PC->FindNearbyTarget(false, 1), 23);
    Select(-1);
    TestEqual(TEXT("Next wraps past the last tie"), PC->FindNearbyTarget(true, 1), 20);
    Select(0);
    TestEqual(TEXT("Without a pivot Next starts at farthest"), PC->FindNearbyTarget(true, 1), -1);
    TestEqual(TEXT("Without a pivot Previous starts at nearest"), PC->FindNearbyTarget(true, -1), 20);
    PC->CycleNearbyTarget(true, 0);
    const uint32 Serial = S.GetSelectedObject().SelectionSerial;
    PC->CycleNearbyTarget(true, 0);
    TestEqual(TEXT("Repeated closest does not reselect or flash"), S.GetSelectedObject().SelectionSerial, Serial);
    auto RadarUpdate = [&](uint8 Stamp, int32 Value, bool Remove = false)
    {
        FACEBinaryWriter Wire;
        Wire.WriteUInt32(Remove ? ACEOpcode::PublicRemovePropertyInt : ACEOpcode::PublicUpdatePropertyInt);
        Wire.WriteUInt8(Stamp);
        Wire.WriteInt32(20);
        Wire.WriteUInt32(133);
        if (!Remove) Wire.WriteInt32(Value);
        S.ReceiveGameMessage(Wire.GetData());
    };
    RadarUpdate(10, ACERadarBehavior::ShowNever);
    TestFalse(TEXT("Live visibility change removes radar blip"), UI->ShouldShowOnRadar(S.WorldObjects[20], S.PlayerGuid));
    TestEqual(TEXT("Hidden monster leaves the keyboard candidates"), PC->FindNearbyTarget(true), 22);
    RadarUpdate(11, ACERadarBehavior::ShowAttacking);
    TestTrue(TEXT("Live update restores blip"), UI->ShouldShowOnRadar(S.WorldObjects[20], S.PlayerGuid));
    RadarUpdate(12, 0, true);
    RadarUpdate(11, ACERadarBehavior::ShowAlways);
    TestEqual(TEXT("Removed radar property rejects older updates"), S.WorldObjects[20].RadarBehavior, ACERadarBehavior::Undefined);
    RadarUpdate(13, ACERadarBehavior::ShowAlways);
    TestEqual(TEXT("Newer radar update restores monster selection"), PC->FindNearbyTarget(true), 20);
    auto& Player = S.WorldObjects.FindOrAdd(S.PlayerGuid);
    Player.Guid = S.PlayerGuid;
    Player.RadarBlipColor = 4;
    FACEBinaryWriter Private;
    Private.WriteUInt32(ACEOpcode::PrivateUpdatePropertyInt);
    Private.WriteUInt8(1);
    Private.WriteUInt32(133);
    Private.WriteInt32(ACERadarBehavior::ShowAlways);
    S.ReceiveGameMessage(Private.GetData());
    TestEqual(TEXT("Private radar update reaches the player object"), Player.RadarBehavior, ACERadarBehavior::ShowAlways);
    TestEqual(TEXT("Visibility updates preserve radar color"), Player.RadarBlipColor, uint8(4));
    TestFalse(TEXT("The player never becomes an extra radar dot"), UI->ShouldShowOnRadar(Player, S.PlayerGuid));
    TestFalse(TEXT("Radar omits the exact indoor rim"), ACERadarVisuals::InsideBlipRange(24.*24., 25.f));
    TestTrue(TEXT("Outdoor range includes 70 meters"), ACERadarVisuals::InsideBlipRange(70.*70., 75.f));

    Add(24, 2, false);
    S.WorldObjects[24].ObjectDescriptionFlags = ACEObjectDescFlag::Portal;
    UI->CombatMode = int32(ACECombatMode::NonCombat);
    UI->CycleKeyboardSelection(TEXT("CompassItem"), 0);
    TestEqual(TEXT("Compass can select a portal without a blip"), S.GetSelectedObject().Guid, 24);
    S.WorldObjects[20].PhysicsState = ACEPhysicsState::ReportCollisionsAsEnvironment;
    UI->CombatMode = int32(ACECombatMode::Missile);
    UI->CycleKeyboardSelection(TEXT("CompassItem"), 0);
    TestEqual(TEXT("Physical combat compass skips portal and environment objects"), S.GetSelectedObject().Guid, 22);
    S.Fellowship.Members.AddDefaulted_GetRef().Guid = 22;
    S.Fellowship.Members.AddDefaulted_GetRef().Guid = -1;
    Select(21);
    UI->CycleKeyboardSelection(TEXT("Fellow"), -1);
    TestEqual(TEXT("Previous fellow from a nonmember starts at the end"), S.GetSelectedObject().Guid, -1);
    UI->CycleKeyboardSelection(TEXT("Fellow"), 1);
    TestEqual(TEXT("Next fellow wraps to the first member"), S.GetSelectedObject().Guid, 22);

    for (int32 Guid : {21, 23, 24}) S.WorldObjects[Guid].ObjectDescriptionFlags = ACEObjectDescFlag::Corpse;
    UI->KeyboardOpenedCorpses.Add(24);
    Select(21);
    UI->CycleKeyboardSelection(TEXT("Corpse"), 1);
    TestEqual(TEXT("Next unopened corpse selects past the current one"), S.GetSelectedObject().Guid, 23);
    TestTrue(TEXT("Next corpse sends a single use for the chosen GUID"), Used == TArray<int32>{23});
    PC->EndUseApproach();
    UI->KeyboardOpenedCorpses.Add(23);
    TestEqual(TEXT("Corpse traversal wraps and skips opened ones"), ACERetailSelection::Find(S, S.PlayerPosition,
        ACERetailSelection::EKind::UnopenedCorpse, 1, 0, false, &UI->KeyboardOpenedCorpses), 21);
    UI->KeyboardOpenedCorpses.Add(21);
    S.CancelPendingUse(TEXT("Simulate completed corpse interaction"));
    UI->CycleKeyboardSelection(TEXT("Corpse"), 1);
    TestTrue(TEXT("With no unopened corpses retail uses the still-selected corpse"),
        Used == TArray<int32>{23, 23});
    PC->EndUseApproach();
    S.CancelPendingUse(TEXT("Simulate completed corpse interaction"));
    Select(20);
    UI->CycleKeyboardSelection(TEXT("Corpse"), 0);
    TestEqual(TEXT("An empty corpse search never uses a selected monster"), Used.Num(), 2);
    return true;
}
#endif
