#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACESession.h"
#include "Protocol/ACEBinaryReader.h"
#include "Protocol/ACEBinaryWriter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEClosedContainerLifetimeTest, "ACE.RetailParity.ClosedContainerLifetime",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEClosedContainerLifetimeTest::RunTest(const FString&)
{
    FACESession Session;
    Session.PlayerGuid=100;Session.State=EACESessionState::InWorld;
    auto Item=[](int32 Guid,int32 Container,bool Pack=false)
    {
        FACEWorldObject O;O.Guid=Guid;O.ContainerId=Container;
        O.Name=TEXT("Hunt loot");O.ItemType=Pack?ACEItemType::Container:ACEItemType::Misc;
        O.ItemsCapacity=Pack?24:0;return O;
    };
    auto View=[&](int32 Guid,const TArray<FACEContainerItemRef>& Refs)
    {
        if(Guid!=701) Session.BeginPendingUse(Guid,0); // Requested ground container; 701 is nested metadata.
        FACEBinaryWriter W;W.WriteUInt32(Guid);W.WriteUInt32(Refs.Num());
        for(const auto& Ref:Refs){W.WriteUInt32(Ref.ItemGuid);W.WriteUInt32(Ref.ContainerType);}
        FACEBinaryReader R(W.GetData());Session.HandleViewContents(R);
    };
    auto Close=[&](int32 Guid)
    {
        FACEBinaryWriter W;W.WriteUInt32(Guid);FACEBinaryReader R(W.GetData());Session.HandleCloseGroundContainer(R);
    };
    auto Expire=[&](double Now){Session.MaintainWorldObjectVisibility(Now,[](int32){return true;});};
    auto PickUp=[&](int32 Guid,bool Pack=false)
    {
        FACEBinaryWriter W;W.WriteUInt32(Guid);W.WriteUInt32(100);W.WriteInt32(0);W.WriteInt32(Pack?1:0);
        FACEBinaryReader R(W.GetData());Session.HandleInventoryPutObjInContainer(R);
    };
    auto FillCorpse=[&]
    {
        View(700,{{701,1},{703,0},{704,0}});View(701,{{702,0}});
        Session.UpsertWorldObject(Item(701,700,true));
        Session.UpsertWorldObject(Item(702,701));Session.UpsertWorldObject(Item(703,700));
    };
    FillCorpse();
    Session.SelectedObject.Guid=703;
    const double ClosedAt=FPlatformTime::Seconds();Close(700);
    TestEqual(TEXT("Closing clears selection immediately even without the loot panel"),Session.SelectedObject.Guid,0);
    TestEqual(TEXT("Closing immediately revokes access"),Session.OpenExternalContainerGuid,0);
    TestTrue(TEXT("Closing immediately removes nested display lists"),Session.ContainerContents.IsEmpty());
    Expire(ClosedAt+24);
    TestEqual(TEXT("Retail grace retains descriptors for delayed receipts"),Session.WorldObjects.Num(),3);
    Session.UpsertWorldObject(Item(704,700)); // late SmartboxQueue create after UIQueue close
    Expire(ClosedAt+26);
    TestEqual(TEXT("Grace retires nested and late-arriving leftover loot"),Session.WorldObjects.Num(),0);
    TestEqual(TEXT("Expired loot is no longer selected"),Session.SelectedObject.Guid,0);

    FillCorpse();Session.SelectObject(702);
    Session.SendNoLongerViewingContents(700);
    TestEqual(TEXT("Local close clears a selection in a nested pack"),Session.SelectedObject.Guid,0);
    FillCorpse();Session.SelectObject(700);Close(700);
    TestEqual(TEXT("The closed corpse itself may stay selected"),Session.SelectedObject.Guid,700);
    FillCorpse();Session.SelectObject(702);PickUp(701,true);Close(700);
    TestEqual(TEXT("Loot already moved with its bag stays selected"),Session.SelectedObject.Guid,702);
    Session.ClearWorldState();Session.PlayerGuid=100;

    {
        Session.State=EACESessionState::InWorld;
        View(700,{{701,0}});
        auto Source=Item(701,700),Target=Item(101,100);
        Source.WeenieClassId=Target.WeenieClassId=42;
        Source.MaxStackSize=Target.MaxStackSize=100;
        Source.StackSize=1;Target.StackSize=22;
        Session.UpsertWorldObject(Source);Session.UpsertWorldObject(Target);
        Session.SendStackableMerge(701,101,1);
        TestTrue(TEXT("Full corpse merge suppresses repeat uses until confirmed"),Session.IsFullStackMergePending(701));
        FACEBinaryWriter Remove;Remove.WriteUInt32(701);
        FACEBinaryReader Removed(Remove.GetData());Session.HandleInventoryRemoveObject(Removed);
        FACEBinaryWriter Count;Count.WriteUInt8(1);Count.WriteUInt32(101);Count.WriteUInt32(23);Count.WriteUInt32(0);
        FACEBinaryReader Updated(Count.GetData());Session.HandleSetStackSize(Updated);
        TestFalse(TEXT("Inventory receipt releases merge reservation"),Session.IsFullStackMergePending(701));
        Source.ContainerId=0;Session.UpsertWorldObject(Source);
        TestFalse(TEXT("Late ownerless create cannot revive merged loot"),Session.WorldObjects.Contains(701));
        TestEqual(TEXT("Loot is credited once to the carried stack"),Session.WorldObjects[101].StackSize,23);
        Source.bHasPosition=true;Session.UpsertWorldObject(Source);
        TestTrue(TEXT("Positioned objects can reuse the removed GUID"),Session.WorldObjects.Contains(701));
        Session.ClearWorldState();Session.PlayerGuid=100;
    }
    auto FirstCorpse=Item(700,0,true);FirstCorpse.bHasPosition=true;FirstCorpse.ObjectDescriptionFlags=ACEObjectDescFlag::Corpse;
    Session.UpsertWorldObject(FirstCorpse);
    int32 Opened=0;
    const auto OpenHandle=Session.OnViewContentsExternal.AddLambda([&](int32){++Opened;});
    FillCorpse();Session.SelectObject(702);
    TestEqual(TEXT("Pack metadata does not generate a second root open"),Opened,1);
    View(800,{});
    TestEqual(TEXT("Changing corpses clears old pack selection"),Session.SelectedObject.Guid,0);
    PickUp(703);
    View(701,{{702,0},{703,0}});
    TestEqual(TEXT("A late pack cannot reclaim loot after the receipt"),Session.WorldObjects[703].ContainerId,100);
    TestEqual(TEXT("A late bag cannot displace the new corpse"),Session.OpenExternalContainerGuid,800);
    TestEqual(TEXT("Only the two root snapshots opened loot"),Opened,2);
    TestFalse(TEXT("Late pack contents stay closed"),Session.ContainerContents.Contains(701));
    Expire(FPlatformTime::Seconds()+26);
    TestFalse(TEXT("Late bag metadata cannot make old loot permanent"),Session.WorldObjects.Contains(702));
    Session.OnViewContentsExternal.Remove(OpenHandle);
    Session.ClearWorldState();Session.PlayerGuid=100;

    FillCorpse();Close(700);
    PickUp(701,true);PickUp(703);
    Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("Delayed pickup preserves the whole bag and its contents"),
        Session.WorldObjects.Contains(701)&&Session.WorldObjects.Contains(702)&&Session.WorldObjects.Contains(703));
    Session.ClearWorldState();Session.PlayerGuid=100;

    FillCorpse();Close(700);
    View(700,{{701,1}});View(701,{{702,0}}); // item 703 is absent from the refreshed list
    Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("Reopening cancels cleanup of refreshed bag contents"),
        Session.WorldObjects.Contains(701)&&Session.WorldObjects.Contains(702));
    TestFalse(TEXT("Reopening does not retain items absent from the new list"),Session.WorldObjects.Contains(703));
    Session.SendNoLongerViewingContents(700);
    TestTrue(TEXT("Local close retires lists without waiting for the server"),Session.ContainerContents.IsEmpty());
    Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("Local close schedules the same cleanup as server close"),Session.WorldObjects.IsEmpty());

    FillCorpse();
    View(800,{}); // replacing the ground container must retire the previous one
    Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("Opening a different corpse retires the previous contents"),Session.WorldObjects.IsEmpty());
    Close(800);

    FillCorpse();Close(700);
    auto Dropped=Item(703,0);Dropped.bHasPosition=true;
    Dropped.Position.CellId=0x7D64000D;Dropped.Position.Location=FVector(34,104,12);
    Session.UpsertWorldObject(Dropped);
    Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("A fresh world drop survives the old container deadline"),Session.WorldObjects.Contains(703));
    Session.ClearWorldState();Session.PlayerGuid=100;

    // ApproachVendor carries its own PublicWeenieDesc records, not a later
    // CreateObject. Reopening within the old close's 25-second grace must
    // renew those records, or the shop keeps icons that select as "Unknown".
    Session.State=EACESessionState::InWorld;
    auto Vendor=[&](const TArray<int32>& Stock)
    {
        FACEBinaryWriter W;
        W.WriteUInt32(900);W.WriteUInt32(ACEItemType::Misc);
        W.WriteUInt32(0);W.WriteUInt32(100000);W.WriteUInt32(1);
        W.WriteFloat(.9f);W.WriteFloat(1.f);W.WriteUInt32(0);
        W.WriteUInt32(0);W.WriteString16L(TEXT(""));W.WriteUInt32(Stock.Num());
        for(int32 Guid:Stock)
        {
            W.WriteUInt32(0xFFFFFFFFu);W.WriteUInt32(Guid);
            W.WriteUInt32(8); // PublicWeenieDesc Value present
            W.WriteString16L(TEXT("Vendor component"));W.WriteUInt16(273);W.WriteUInt16(0x11CB);
            W.WriteUInt32(ACEItemType::Misc);W.WriteUInt32(0);W.Align();
            W.WriteUInt32(50);W.Align();
        }
        FACEBinaryReader R(W.GetData());Session.HandleApproachVendor(R);
        TestEqual(TEXT("Vendor snapshot fully decoded"),R.Remaining(),0);
    };
    Vendor({901,902});Session.SendNoLongerViewingContents(900);
    Vendor({901,903}); // one returning listing, one new, one no longer sold
    Expire(FPlatformTime::Seconds()+26);
    FACEWorldObject Stock;
    TestTrue(TEXT("Reopened vendor retains returning item details"),Session.GetWorldObject(901,Stock));
    TestEqual(TEXT("Reopened vendor retains purchase value"),Stock.Value,50);
    Session.SelectObject(901);
    TestEqual(TEXT("Returning stock selects by name without reopening again"),Session.SelectedObject.Name,FString(TEXT("Vendor component")));
    TestTrue(TEXT("New vendor stock survives old cleanup"),Session.WorldObjects.Contains(903));
    TestFalse(TEXT("Stock absent from refreshed vendor still expires"),Session.WorldObjects.Contains(902));
    Session.SendNoLongerViewingContents(900);Expire(FPlatformTime::Seconds()+26);
    TestTrue(TEXT("Closing refreshed vendor still releases all stock descriptors"),Session.WorldObjects.IsEmpty());
    Session.ClearWorldState();Session.PlayerGuid=100;

    auto MeasureInventory=[&](const TCHAR* Phase)
    {
        const double Start=FPlatformTime::Seconds();
        for(int I=0;I<200;++I){TArray<int32> Items;Session.GetPackItemGuids(100,Items);}
        AddInfo(FString::Printf(TEXT("%s: %d object records; inventory query %.3f us"),Phase,
            Session.WorldObjects.Num(),(FPlatformTime::Seconds()-Start)*1.e6/200));
    };
    Session.UpsertWorldObject(Item(101,100));
    MeasureInventory(TEXT("Before hunt"));
    int32 Peak=0;
    // Replay 2,160 corpse visits (three hours at one kill every five seconds).
    // Advance the cleanup clock instead of waiting for real-time expiration.
    // ACE closes the list without sending DeleteObject for leftover loot.
    for(int Visit=0;Visit<2160;++Visit)
    {
        const int32 Corpse=1000+Visit*32;
        Session.UpsertWorldObject(Item(Corpse,0,true));
        TArray<FACEContainerItemRef> Refs;
        for(int N=1;N<=20;++N)Refs.Add({Corpse+N,0});
        View(Corpse,Refs);
        for(const auto& Ref:Refs)Session.UpsertWorldObject(Item(Ref.ItemGuid,Corpse));
        Close(Corpse);
        Session.DeleteWorldObject(Corpse);
        Peak=FMath::Max(Peak,Session.WorldObjects.Num());
        Expire(FPlatformTime::Seconds()+26);
    }
    MeasureInventory(TEXT("After hunt and Stop-equivalent idle cleanup"));
    TestEqual(TEXT("Closed corpse loot cannot accumulate over a long hunt"),Session.WorldObjects.Num(),1);
    TestTrue(TEXT("Live records stay bounded by current loot, not total kills"),Peak<=21);
    TestTrue(TEXT("Carried inventory survives cleanup"),Session.WorldObjects.Contains(101));
    TestTrue(TEXT("All deferred cleanup records are released"),Session.ClosedContainerItemDeadlines.IsEmpty());
    // Exercise the production network tick as well as explicit clock advancement:
    // cleanup must not depend on UCM running, a HUD, or a drawing viewport.
    View(700,{{701,0}});Session.UpsertWorldObject(Item(701,700));Close(700);
    Session.ClosedContainerItemDeadlines[701]=FPlatformTime::Seconds()-1;
    Session.NextClosedContainerExpiryAt=0;Session.Tick(0);
    TestFalse(TEXT("Stopped automation still receives session cleanup"),Session.WorldObjects.Contains(701));
    FACEWorldObject Corpse = Item(801, 0, true);
    Corpse.ObjectDescriptionFlags |= ACEObjectDescFlag::Corpse;
    View(Corpse.Guid, {});
    Session.UpsertWorldObject(Corpse);
    TestTrue(TEXT("Contents received before the corpse description count as opened"),
        Session.WorldObjects[Corpse.Guid].bCorpseOpenedByPlayer);
    Close(Corpse.Guid);
    Session.UpsertWorldObject(Corpse);
    TestTrue(TEXT("Closing and refreshing the same corpse preserves opening history"),
        Session.WorldObjects[Corpse.Guid].bCorpseOpenedByPlayer);
    Session.UpsertWorldObject(Corpse, true);
    TestFalse(TEXT("A replacement corpse starts unopened"),
        Session.WorldObjects[Corpse.Guid].bCorpseOpenedByPlayer);
    View(Corpse.Guid, {});
    TestTrue(TEXT("Contents received after the corpse description count as opened"),
        Session.WorldObjects[Corpse.Guid].bCorpseOpenedByPlayer);
    return !HasAnyErrors();
}
#endif
