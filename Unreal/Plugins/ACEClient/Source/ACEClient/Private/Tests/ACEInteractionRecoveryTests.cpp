#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "ACESession.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEInteractionRecoveryTest, "ACE.Network.InteractionRecovery",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEInteractionRecoveryTest::RunTest(const FString&)
{
    FACESession Session; Session.State = EACESessionState::InWorld; Session.PlayerGuid = 100;
    auto Deliver = [&](uint32 Opcode, uint32 Type, uint32 Context, const FString& Prompt)
    {
        FACEBinaryWriter W; W.WriteUInt32(100); W.WriteUInt32(1); W.WriteUInt32(Opcode);
        W.WriteUInt32(Type); W.WriteUInt32(Context); if (Opcode == 0x274) W.WriteString16L(Prompt);
        FACEBinaryReader R(W.GetData()); Session.HandleGameEvent(R);
    };
    Deliver(0x274,7,29,TEXT("Would you like to start a monster fight?"));
    Deliver(0x274,7,29,TEXT("Would you like to start a monster fight?"));
    TestEqual(TEXT("Duplicate request creates one prompt"), Session.GetConfirmations().Num(),1);
    TestFalse(TEXT("Wrong context cannot answer another question"),Session.RespondToConfirmation(7,28,true));
    const uint32 Before=Session.NextGameActionSequence;
    TestTrue(TEXT("Accept sends the pending reply"),Session.RespondToConfirmation(7,29,true));
    TestEqual(TEXT("One confirmation action is sent"),Session.NextGameActionSequence,Before+1);
    TestFalse(TEXT("Repeated click cannot submit twice"),Session.RespondToConfirmation(7,29,true));
    Deliver(0x274,7,30,TEXT("Next fight?")); Deliver(0x274,5,31,TEXT("Craft?"));
    Deliver(0x276,7,30,TEXT(""));
    TestEqual(TEXT("Server Done only withdraws the matching prompt"),Session.GetConfirmations().Num(),1);
    TestTrue(TEXT("Decline also closes the pending request"),Session.RespondToConfirmation(5,31,false));
    Session.SendCastSpell(0,100);
    TestFalse(TEXT("Invalid spell does not enter casting state"),Session.IsPlayerCasting());
    Session.SendCastSpell(12,100);
    TestTrue(TEXT("Manual and UCM targeted casts share the session state"),Session.IsPlayerCasting());
    Session.EmitChatMessage(TEXT("Your spell fizzles"),TEXT("Other player"),ACEChatMessageType::Tell);
    TestTrue(TEXT("Player tells cannot finish another player's cast"),Session.IsPlayerCasting());
    FACEBinaryWriter CastDone;CastDone.WriteUInt32(0);FACEBinaryReader CastDoneReader(CastDone.GetData());Session.HandleUseDone(CastDoneReader);
    TestFalse(TEXT("Server completion ends casting"),Session.IsPlayerCasting());
    Session.SendCastSpell(12);
    Session.EmitChatMessage(TEXT("Your movement disrupted spell casting!"),TEXT(""),ACEChatMessageType::Magic);
    TestFalse(TEXT("Manual movement interruption ends untargeted cast"),Session.IsPlayerCasting());
    Session.SendUseWithTarget(9,100);
    TestFalse(TEXT("Generic use is independent of casting"),Session.IsPlayerCasting());
    Session.SendItemSpell(9,100);
    TestTrue(TEXT("Activating a spell on a wand counts as casting"),Session.IsPlayerCasting());
    Session.PlayerCastDeadline=FPlatformTime::Seconds()-0.01;
    TestFalse(TEXT("Missing terminal signal expires"),Session.IsPlayerCasting());
    Session.EmitChatMessage(TEXT("You begin to cast"),TEXT(""),ACEChatMessageType::Spellcasting);
    TestTrue(TEXT("Server windup recovers a missed local start"),Session.IsPlayerCasting());
    Session.SetState(EACESessionState::EnteringWorld);
    TestFalse(TEXT("Leaving world clears character cast state"),Session.IsPlayerCasting());
    Session.SetState(EACESessionState::InWorld);
    TestFalse(TEXT("Returning to world does not restore old cast"),Session.IsPlayerCasting());
    Session.LastServerPacketAt=100.;
    TestFalse(TEXT("Normal packet gap is tolerated"),Session.HasConnectionTimedOut(119.));
    TestFalse(TEXT("The v170 twenty-second dropout is tolerated"),Session.HasConnectionTimedOut(121.));
    TestFalse(TEXT("Retail keeps the session at exactly 140 seconds"),Session.HasConnectionTimedOut(240.));
    TestTrue(TEXT("An active client times out beyond retail's 140 seconds"),Session.HasConnectionTimedOut(240.01));
    Session.LastServerPacketAt=120.; TestFalse(TEXT("Fresh received packet restores liveness"),Session.HasConnectionTimedOut(121.));
    Session.State=EACESessionState::Failed; TestFalse(TEXT("Authentication failure cannot start a reconnect loop"),Session.HasConnectionTimedOut(200.));
    Session.State=EACESessionState::InWorld;
    for(bool DeleteFirst:{false,true})for(bool Returned:{false,true})
    {
        FACEWorldObject Gift;Gift.Guid=901;Gift.ContainerId=100;Gift.Name=TEXT("Offered salvage");
        FACEWorldObject Kept=Gift;Kept.Guid=902;
        Session.WorldObjects.Add(Gift.Guid,Gift);Session.WorldObjects.Add(Kept.Guid,Kept);
        Session.TradeSelfItems={Gift.Guid};Session.TradePartnerGuid=200;
        FACEBinaryWriter Deleted;Deleted.WriteUInt32(Gift.Guid);
        if(DeleteFirst){FACEBinaryReader R(Deleted.GetData());Session.HandleObjectDelete(R);}
        if(DeleteFirst&&Returned)Session.UpsertWorldObject(Gift);
        FACEBinaryWriter Complete;Complete.WriteUInt32(0x0529);FACEBinaryReader C(Complete.GetData());Session.HandleWeenieError(C);
        FACEBinaryWriter Reset;Reset.WriteUInt32(100);FACEBinaryReader R(Reset.GetData());Session.HandleResetTradeEvent(R);
        if(!DeleteFirst){FACEBinaryReader D(Deleted.GetData());Session.HandleObjectDelete(D);}
        if(!DeleteFirst&&Returned)Session.UpsertWorldObject(Gift);
        TestEqual(TEXT("Completed trade removes transferred items and preserves server-returned items in either order"),Session.WorldObjects.Contains(Gift.Guid),Returned);
        TestTrue(TEXT("Completed trade preserves items not offered"),Session.WorldObjects.Contains(Kept.Guid));
        Session.WorldObjects.Remove(Gift.Guid);Session.WorldObjects.Remove(Kept.Guid);
    }
    // A missing reply must not make every subsequent door/NPC use busy forever.
    Session.SendUseItem(200);
    TestTrue(TEXT("Use remains busy while its response is outstanding"),Session.IsUseBusy());
    const double Started=Session.UseStartedAt;
    Session.CheckPendingUseTimeout(Started+29.9);
    TestTrue(TEXT("Normal approach/animation wait is retained"),Session.IsUseBusy());
    const uint32 Sent=Session.NextGameActionSequence;
    int32 Released=0;
    Session.OnUseDone.AddLambda([&](uint32){++Released;});
    Session.CheckPendingUseTimeout(Started+30.1);
    TestFalse(TEXT("Missing completion releases the local use gate"),Session.IsUseBusy());
    TestEqual(TEXT("Timeout never replays a potentially destructive action"),Session.NextGameActionSequence,Sent);
    Session.CheckPendingUseTimeout(Started+60);
    TestEqual(TEXT("Timeout releases controller state only once"),Released,1);
    Session.SendUseWithTarget(201,200);
    int32 ReleasesAtFailure=-1;
    Session.OnMoveToFailed.AddLambda([&](uint32){ReleasesAtFailure=Released;});
    Session.ReportMoveToFailure(0x003D);
    TestEqual(TEXT("Failed approach is stopped before completion clears controller state"),ReleasesAtFailure,1);
    TestFalse(TEXT("Failed approach releases targeted use immediately"),Session.IsUseBusy());
    Session.SendUseItem(200);
    FACEBinaryWriter Portal;Portal.WriteUInt16(1);Portal.Align();
    FACEBinaryReader PortalReader(Portal.GetData());Session.HandlePlayerTeleport(PortalReader);
    TestFalse(TEXT("Portal entry cannot carry an old use lock into the destination"),Session.IsUseBusy());
    Session.SendUseItem(200);
    FACEBinaryWriter BadDone;BadDone.WriteUInt16(0);FACEBinaryReader BadReader(BadDone.GetData());Session.HandleUseDone(BadReader);
    TestTrue(TEXT("Truncated completion cannot release an active use"),Session.IsUseBusy());
    FACEBinaryWriter Done;Done.WriteUInt32(0);FACEBinaryReader DoneReader(Done.GetData());Session.HandleUseDone(DoneReader);
    TestFalse(TEXT("Valid completion allows the next use"),Session.IsUseBusy());
    Session.SendUseItem(200);Session.PendingEquipmentGuid=222;
    Session.CheckPendingUseTimeout(Session.UseStartedAt+31);
    TestTrue(TEXT("Use recovery does not clear an unrelated equipment transaction"),Session.IsUseBusy());
    Session.CancelEquipmentSwap();
    Session.SendUseItem(200);Session.SetState(EACESessionState::CharacterSelect);
    TestFalse(TEXT("Leaving a character clears its use lock"),Session.IsUseBusy());
    Session.State=EACESessionState::InWorld;
    FACEWorldObject Door;Door.Guid=210;Door.bHasPosition=true;Door.ItemUseable=32;
    Door.ObjectDescriptionFlags=ACEObjectDescFlag::Door;Session.WorldObjects.Add(Door.Guid,Door);
    Session.SendUseItem(Door.Guid);
    Session.CancelWorldUseApproach();
    TestFalse(TEXT("Manual movement or a blocked approach releases a direct world interaction"),Session.IsUseBusy());
    for(int32 Mode:{1,2,4,8}) for(uint32 Error:{0x001Du,0x0036u})
    {
        Session.PlayerVitals.CombatMode=Mode;
        Session.SendUseItem(Door.Guid);
        FACEBinaryWriter W;W.WriteUInt32(Error);FACEBinaryReader R(W.GetData());Session.HandleWeenieError(R);
        TestFalse(TEXT("A rejected world Use cannot leave R locally busy in any combat stance"),Session.IsUseBusy());
        TestEqual(TEXT("Use rejection does not force a stance change"),Session.PlayerVitals.CombatMode,Mode);
        Session.SendUseItem(Door.Guid);TestTrue(TEXT("The next explicit use can start"),Session.IsUseBusy());
        Session.ClearPendingUse();
    }
    FACEWorldObject Drink;Drink.Guid=211;Drink.ContainerId=Session.PlayerGuid;Session.WorldObjects.Add(Drink.Guid,Drink);
    Session.SendUseItem(Drink.Guid);
    Session.CancelWorldUseApproach();
    TestTrue(TEXT("Cancelling world navigation cannot cancel inventory consumption"),Session.IsUseBusy());
    FACEBinaryWriter Busy;Busy.WriteUInt32(0x001D);FACEBinaryReader BusyReader(Busy.GetData());Session.HandleWeenieError(BusyReader);
    TestTrue(TEXT("Unrelated combat errors retain an inventory consumption lock"),Session.IsUseBusy());
    Session.ClearPendingUse();Session.SendUseWithTarget(Drink.Guid,Door.Guid);
    Session.CancelWorldUseApproach();
    TestTrue(TEXT("Cancelling world navigation cannot cancel an item-on-target operation"),Session.IsUseBusy());
    FACEBinaryReader TargetBusyReader(Busy.GetData());Session.HandleWeenieError(TargetBusyReader);
    TestTrue(TEXT("Unrelated combat errors retain a targeted-use lock"),Session.IsUseBusy());
    Session.ClearPendingUse();Session.WorldObjects.Remove(Door.Guid);Session.WorldObjects.Remove(Drink.Guid);
    int32 Speech=0,Chat=0,Damage=0;
    Session.OnNPCSpeech.AddLambda([&](int32 Guid,const FString& Text){if(Guid==200 && Text==TEXT("Welcome")) ++Speech;});
    Session.OnChatMessage.AddLambda([&](const FString&,const FString&,int32){++Chat;});
    Session.OnCombatFeedback.AddLambda([&](const FString&,int32 Amount,bool,bool){Damage=Amount;});
    // Health feedback now requires a positioned, nearby target (stale targets
    // after teleport are deliberately ignored). Model an actual nearby NPC.
    Session.PlayerPosition.CellId=0x7D640001;
    FACEWorldObject NPC; NPC.Guid=200; NPC.ItemType=ACEItemType::Creature;
    NPC.bHasPosition=true; NPC.Position=Session.PlayerPosition; Session.WorldObjects.Add(200,NPC);
    FACEBinaryWriter Tell; Tell.WriteString16L(TEXT("Welcome"));Tell.WriteString16L(TEXT("Bookie"));
    Tell.WriteUInt32(200);Tell.WriteUInt32(100);Tell.WriteUInt32(ACEChatMessageType::Tell);Tell.WriteUInt32(0);
    FACEBinaryReader TellReader(Tell.GetData());Session.HandleTell(TellReader);
    TestEqual(TEXT("NPC speech is available above the exact sender"),Speech,1);
    TestEqual(TEXT("NPC speech remains in the regular chat log"),Chat,1);
    FACEBinaryWriter Hit;Hit.WriteString16L(TEXT("Drudge"));Hit.WriteUInt32(1);Hit.WriteDouble(.2);Hit.WriteUInt32(42);Hit.WriteUInt32(0);Hit.WriteUInt64(0);
    FACEBinaryReader HitReader(Hit.GetData());Session.HandleCombatAttackerNotification(HitReader);
    TestEqual(TEXT("Floating damage uses the server amount"),Damage,42);
    TestEqual(TEXT("Combat feedback also remains in chat"),Chat,2);
    int32 HealthEvents=0,LastGuid=0,LastChange=0; uint32 LastFlags=0;
    Session.OnHealthFeedback.AddLambda([&](int32 Guid,int32 Change,uint32 Flags){++HealthEvents;LastGuid=Guid;LastChange=Change;LastFlags=Flags;});
    auto DeliverHealth=[&](int32 Guid,int32 Change,uint32 Flags,int32 Trim=0)
    {
        FACEBinaryWriter W;W.WriteUInt32(100);W.WriteUInt32(1);W.WriteUInt32(0xF7D2);
        W.WriteUInt32(Guid);W.WriteInt32(Change);W.WriteUInt32(Flags);
        auto Bytes=W.GetData();if(Trim)Bytes.SetNum(Bytes.Num()-Trim);
        FACEBinaryReader Reader(Bytes);Session.HandleGameEvent(Reader);
    };
    Session.VRCapabilities=63;DeliverHealth(200,-30,1);TestEqual(TEXT("Legacy capabilities cannot receive health extensions"),HealthEvents,0);
    Session.VRCapabilities=127;DeliverHealth(200,-30,3);
    TestEqual(TEXT("Magic critical damage is delivered once"),HealthEvents,1);
    TestEqual(TEXT("Numbers carry the exact target ID, not its name"),LastGuid,200);
    TestEqual(TEXT("Damage retains its signed amount"),LastChange,-30);TestEqual(TEXT("Magic and critical flags survive transport"),LastFlags,3u);
    DeliverHealth(100,40,1);TestEqual(TEXT("Healing is delivered for the local player"),LastChange,40);
    DeliverHealth(999,-30,0);DeliverHealth(200,-30,8);DeliverHealth(200,0,0);DeliverHealth(200,-30,0,1);
    TestEqual(TEXT("Unknown targets, flags, empty damage and truncated packets are ignored"),HealthEvents,2);
    Session.Disconnect(); TestTrue(TEXT("Disconnect withdraws all prompts"),Session.GetConfirmations().IsEmpty());
    {
        FACESession Inv;Inv.State=EACESessionState::InWorld;Inv.PlayerGuid=100;
        FACEWorldObject Ground;Ground.Guid=611;Ground.bHasPosition=true;Inv.WorldObjects.Add(611,Ground);
        Inv.SendStackableMerge(0,612,1);
        TestEqual(TEXT("Locally refused stack request never reports busy"),Inv.GetRetailInventoryBusyState(),0);
        Inv.SendPutItemInContainer(611,100,0,false);
        TestEqual(TEXT("Ground transfer reports pickup until the server replies"),Inv.GetRetailInventoryBusyState(),4);
        FACEBinaryWriter Failed;Failed.WriteUInt32(611);Failed.WriteUInt32(1);
        FACEBinaryReader Refusal(Failed.GetData());Inv.HandleInventoryServerSaveFailed(Refusal);
        TestEqual(TEXT("Server refusal releases exact ground item"),Inv.GetRetailInventoryBusyState(),0);
        auto& Owned=Inv.WorldObjects.FindChecked(611);Owned.ContainerId=100;Owned.bHasPosition=false;Owned.StackSize=10;
        Inv.SendPutItemInContainer(611,100,0,false);
        TestEqual(TEXT("Reordering an owned item reports move"),Inv.GetRetailInventoryBusyState(),5);
        Inv.ApplyInventoryContainment(611,100,0,0);
        TestEqual(TEXT("Matching authoritative containment releases move"),Inv.GetRetailInventoryBusyState(),0);
        Inv.SendStackableSplitToContainer(611,100,0,4);
        TestEqual(TEXT("Sent split reports split"),Inv.GetRetailInventoryBusyState(),2);
        FACEBinaryWriter StackUpdate;StackUpdate.WriteUInt8(1);StackUpdate.WriteUInt32(611);StackUpdate.WriteUInt32(6);StackUpdate.WriteUInt32(0);
        FACEBinaryReader StackReceipt(StackUpdate.GetData());Inv.HandleSetStackSize(StackReceipt);
        TestEqual(TEXT("Authoritative stack drop to expected quantity releases split"),Inv.GetRetailInventoryBusyState(),0);
        Inv.SendDropItem(611);Inv.SetState(EACESessionState::EnteringWorld);Inv.SetState(EACESessionState::InWorld);
        TestEqual(TEXT("Previous world's item action cannot leak to next character"),Inv.GetRetailInventoryBusyState(),0);
    }
    {
        FACESession DropSession;DropSession.State=EACESessionState::InWorld;DropSession.PlayerGuid=100;
        DropSession.WatchNamedDrop(123);
        FACEBinaryWriter Other;Other.WriteUInt32(124);FACEBinaryReader OtherDrop(Other.GetData());
        DropSession.HandleInventoryPutObjIn3D(OtherDrop);
        TestFalse(TEXT("Unrelated world placement cannot confirm a named drop"),DropSession.DidConfirmNamedDrop(123));
        FACEBinaryWriter Correct;Correct.WriteUInt32(123);FACEBinaryReader ExactDrop(Correct.GetData());
        DropSession.HandleInventoryPutObjIn3D(ExactDrop);
        TestTrue(TEXT("Exact world-placement packet confirms the observed item"),DropSession.DidConfirmNamedDrop(123));
        DropSession.WatchNamedDrop(123);
        TestFalse(TEXT("New command cannot reuse previous placement receipt"),DropSession.DidConfirmNamedDrop(123));
        DropSession.SetState(EACESessionState::EnteringWorld);
        TestFalse(TEXT("World exit clears pending named-drop observation"),DropSession.DidConfirmNamedDrop(123));
    }
    Session.State=EACESessionState::AwaitConnectRequest;Session.LoginRequestAt=FPlatformTime::Seconds()-21.;Session.Tick(.016f);
    TestEqual(TEXT("An unavailable server cannot leave recovery connecting forever"),Session.State,EACESessionState::Failed);
    return true;
}
#endif
