#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ACESession.h"
#include "Protocol/ACEHash32.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "Common/UdpSocketBuilder.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEReceiveKeepaliveTest,"ACE.Network.ReceivePortKeepalive",
 EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::EngineFilter)
bool FACEReceiveKeepaliveTest::RunTest(const FString&)
{
 auto* Sockets=ISocketSubsystem::Get();
 auto* Server=FUdpSocketBuilder(TEXT("Receive port fixture")).AsNonBlocking().BoundToPort(0).Build();
 ON_SCOPE_EXIT { if(Server){Server->Close();Sockets->DestroySocket(Server);} };
 if(!TestNotNull(TEXT("Loopback listener"),Server))return false;
 auto Destination=Sockets->CreateInternetAddr();Destination->SetIp(0x7f000001);Destination->SetPort(Server->GetPortNo());
 for(bool GDLE:{false,true})
 for(double Interval:{20.0,110.0})
 {
  FACESession Session;Session.Creds.bGDLE=GDLE;Session.State=EACESessionState::InWorld;
  Session.ReceivePortKeepaliveInterval=Interval;
  Session.SocketS2C=FUdpSocketBuilder(TEXT("Receive port client")).AsNonBlocking().BoundToPort(0).Build();
  Session.ServerS2CAddr=Destination;Session.LastReceivePortKeepaliveAt=100;
  const uint32 Sequence=Session.NextPacketSequence;
  // Model mobile (60-second) and desktop (180-second) NAT expiry without an
  // outbound datagram. Verify actual socket, destination, and retail wire bytes
  // over eleven minutes, without sleeping or contacting a real game server.
  double LastOutbound=100;int Count=0;
  for(double Now=100;Now<=760;Now+=1)
  {
   Session.MaintainReceivePort(Now);
   uint32 Pending=0;
   if(Server->HasPendingData(Pending))
   {
    uint8 Bytes[128];int32 Read=0;auto From=Sockets->CreateInternetAddr();
    if(!TestTrue(TEXT("Keepalive received"),Server->RecvFrom(Bytes,sizeof(Bytes),Read,*From)))return false;
    TestEqual(TEXT("Keepalive uses world-update receive socket"),From->GetPort(),Session.SocketS2C->GetPortNo());
    TestEqual(TEXT("NOP is exactly one eight-byte optional header"),Read,28);
    FACEBinaryReader R(Bytes,Read);
    TestEqual(TEXT("Keepalive is unsequenced"),R.ReadUInt32(),0u);
    const auto Flags=EACEPacketHeaderFlags(R.ReadUInt32());
    TestEqual(TEXT("Plain CICMD, not an encrypted gameplay packet"),uint32(Flags),0x00400000u);
    const uint32 Checksum=R.ReadUInt32();TestEqual(TEXT("Retail keepalive recipient ID is zero"),R.ReadUInt16(),uint16(0));
    const uint16 Time=R.ReadUInt16(),Size=R.ReadUInt16(),Iteration=R.ReadUInt16();
    TestEqual(TEXT("Connectionless interval"),Time,uint16(0));TestEqual(TEXT("Connectionless iteration"),Iteration,uint16(0));
    TestEqual(TEXT("Valid cleartext CRC"),Checksum,FACESession::HeaderHash32(0,Flags,0,Time,Size,Iteration)+FACEHash32::Calculate(Bytes+20,8));
    TestEqual(TEXT("cmdNOP"),R.ReadUInt32(),1u);TestEqual(TEXT("NOP param zero"),R.ReadUInt32(),0u);
    TestEqual(TEXT("Platform keepalive cadence"),Now-LastOutbound,Interval);
    LastOutbound=Now;++Count;
   }
   TestTrue(TEXT("Receive NAT mapping never expires"),Now-LastOutbound<(Interval==20.0?60.0:180.0));
  }
  TestEqual(TEXT("Keepalives continue across multiple reported disconnect windows"),Count,int32(660/Interval));
  TestEqual(TEXT("Keepalives never consume gameplay sequence numbers"),Session.NextPacketSequence,Sequence);
  TestTrue(TEXT("No keepalive enters the gameplay retransmission cache"),Session.CachedC2SPackets.IsEmpty());
  for(auto State:{EACESessionState::Disconnected,EACESessionState::AwaitConnectRequest,EACESessionState::Failed})
  {
   Session.State=State;Session.MaintainReceivePort(1000);uint32 Pending=0;
   TestFalse(TEXT("Inactive/login states cannot send keepalives"),Server->HasPendingData(Pending));
  }
 }
 return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMobileSessionResumeTest, "ACE.Network.MobileSessionResume",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEMobileSessionResumeTest::RunTest(const FString&)
{
	ISocketSubsystem* Sockets = ISocketSubsystem::Get();
	FSocket* Server = FUdpSocketBuilder(TEXT("Mobile session peer")).AsNonBlocking().BoundToPort(0).Build();
	ON_SCOPE_EXIT { if (Server) Sockets->DestroySocket(Server); };
	if (!TestNotNull(TEXT("Loopback peer"), Server)) return false;
	auto Peer = Sockets->CreateInternetAddr();
	Peer->SetIp(0x7f000001);
	Peer->SetPort(Server->GetPortNo());

	FACESession Session;
	Session.EnterMobileBackground();
	TestFalse(TEXT("No heartbeat before login"), Session.BackgroundHeartbeat.IsValid());
	Session.State = EACESessionState::InWorld;
	Session.Creds.Host = TEXT("127.0.0.1");
	Session.Creds.Port = Peer->GetPort();
	Session.PlayerGuid = 12345;
	Session.ClientId = 7;
	Session.NextPacketSequence = 19;
	Session.HighestServerSequence = Session.LastReceivedPacketSequence = 14;
	Session.IssacClient = MakeUnique<FACEIsaac>(1);
	Session.IssacServer = MakeUnique<FACECryptoSystem>(2);
	Session.SocketC2S = FUdpSocketBuilder(TEXT("Mobile session primary")).AsNonBlocking().BoundToPort(0).Build();
	Session.SocketS2C = FUdpSocketBuilder(TEXT("Mobile session receive")).AsNonBlocking().BoundToPort(0).Build();
	if (!Session.SocketC2S || !Session.SocketS2C) return false;
	Session.ServerC2SAddr = Session.ServerS2CAddr = Peer;
	const double Now = FPlatformTime::Seconds();
	Session.LastTransportTickAt = Session.LastServerPacketAt = Session.PacketTimeOrigin = Now - 180.;
	Session.EnterMobileBackground();
	const auto* Worker = Session.BackgroundHeartbeat.Get();
	Session.EnterMobileBackground();
	TestTrue(TEXT("Duplicate background event shares one heartbeat"), Worker && Worker == Session.BackgroundHeartbeat.Get());
	Session.Tick(.016f);
	TestEqual(TEXT("Background has no gameplay tick"), Session.LastTransportTickAt, Now - 180.);

	uint8 Data[128];
	TArray<uint8> Ack;
	auto PrimaryClient = Sockets->CreateInternetAddr();
	// Observe two actual pulses with the game thread stopped between them.
	for (int32 Pulse = 0; Pulse < 2; ++Pulse)
	{
		bool bGotAck = false, bGotNop = false;
		for (int32 Index = 0; Index < 2; ++Index)
		{
			if (!TestTrue(TEXT("Background datagram arrives independently of Tick"),
				Server->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(18)))) return false;
			auto From = Sockets->CreateInternetAddr();
			int32 Read = 0;
			if (!Server->RecvFrom(Data, sizeof(Data), Read, *From) || Read < 24) return false;
			FACEBinaryReader R(Data, Read);
			const uint32 Sequence = R.ReadUInt32();
			const auto Flags = static_cast<EACEPacketHeaderFlags>(R.ReadUInt32());
			const uint32 CRC = R.ReadUInt32();
			const uint16 Id = R.ReadUInt16(), Time = R.ReadUInt16(), Size = R.ReadUInt16(), Iteration = R.ReadUInt16();
			TestEqual(TEXT("Exact body size"), int32(Size), Read - 20);
			TestEqual(TEXT("Valid checksum"), CRC, FACESession::HeaderHash32(Sequence, Flags, Id, Time, Size, Iteration)
				+ FACEHash32::Calculate(Data + 20, Read - 20));
			if (Flags == EACEPacketHeaderFlags::AckSequence)
			{
				bGotAck = true;
				TestEqual(TEXT("ACK uses primary socket"), From->GetPort(), Session.SocketC2S->GetPortNo());
				TestEqual(TEXT("Repeats last outbound sequence"), Sequence, 18u);
				TestEqual(TEXT("Only acknowledges contiguous receipt"), R.ReadUInt32(), 14u);
				TestEqual(TEXT("Uses current session ID"), Id, uint16(7));
				Ack.Reset();
				Ack.Append(Data, Read);
				PrimaryClient = From;
			}
			else if (Flags == EACEPacketHeaderFlags::CICMDCommand)
			{
				bGotNop = true;
				TestEqual(TEXT("NOP uses receive socket"), From->GetPort(), Session.SocketS2C->GetPortNo());
				TestEqual(TEXT("Connectionless NOP"), R.ReadUInt32(), 1u);
			}
		}
		if (!TestTrue(TEXT("Both mappings refreshed"), bGotAck && bGotNop)) return false;
	}
	TestEqual(TEXT("Heartbeat does not consume a gameplay sequence"), Session.NextPacketSequence, 19u);
	TestTrue(TEXT("No background gameplay sent"), Session.CachedC2SPackets.IsEmpty());
	int32 Sent = 0;
	Server->SendTo(Ack.GetData(), Ack.Num(), Sent, *PrimaryClient);
	if (!TestEqual(TEXT("Peer ACK queued before foreground"), Sent, Ack.Num())) return false;
	Session.ResumeMobileSession();
	const double Deadline = Session.MobileResumeGraceUntil;
	Session.ResumeMobileSession();
	TestEqual(TEXT("Duplicate foreground does not extend the reply window"), Session.MobileResumeGraceUntil, Deadline);
	TestFalse(TEXT("Heartbeat joined before normal transport resumes"), Session.BackgroundHeartbeat.IsValid());
	Session.Tick(.016f);
	TestTrue(TEXT("Queued peer feedback processed on resume"), Session.LastValidControlAt >= Now);
	TestEqual(TEXT("Same character remains in world"), Session.PlayerGuid, 12345);
	TestTrue(TEXT("No login transition"), Session.State == EACESessionState::InWorld);

	Session.LastValidControlAt = 0.;
	Session.LastServerPacketAt = Now - 180.;
	Session.Tick(.016f);
	TestTrue(TEXT("Late peer has a bounded window to reply"), Session.State == EACESessionState::InWorld);
	TestTrue(TEXT("Real silence still expires"), Session.HasConnectionTimedOut(Deadline + 1.));
	Session.RequestLogOff();
	TestEqual(TEXT("Immediate logout preserves the foreground reply window"), Session.MobileResumeGraceUntil, Deadline);
	const uint32 AfterRequest = Session.NextFragmentSequence;
	Session.Tick(60.f);
	TestTrue(TEXT("Time spent away before Logout cannot expire the new request"), Session.IsLogOffPending());
	TestEqual(TEXT("A long first frame cannot duplicate a new logout request"), Session.NextFragmentSequence, AfterRequest);
	Session.NextLogOffRetryAt = FPlatformTime::Seconds() - 1.;
	Session.Tick(.016f);
	TestEqual(TEXT("An unanswered logout is retried"), Session.NextFragmentSequence, AfterRequest + 1);

	FACEBinaryWriter LoggedOff;
	LoggedOff.WriteUInt32(ACEOpcode::CharacterLogOff);
	Session.HandleGameMessage(LoggedOff.GetData());
	TestEqual(TEXT("Server confirmation stops request retries"), Session.NextLogOffRetryAt, 0.);
	TestTrue(TEXT("Still waiting for the authoritative roster"), Session.IsLogOffPending());
	Session.EnterMobileBackground();
	TestTrue(TEXT("A second app switch keeps the pending logout connection alive"), Session.BackgroundHeartbeat.IsValid());
	Session.LogOffDeadline = FPlatformTime::Seconds() - 1.;
	Session.ResumeMobileSession();
	TestEqual(TEXT("An expired logout gets a reply window on resume"), Session.LogOffDeadline, Session.MobileResumeGraceUntil);
	Session.Tick(60.f);
	TestTrue(TEXT("Late roster can still arrive after the second app switch"), Session.IsLogOffPending());
	FACEBinaryWriter Roster;
	Roster.WriteUInt32(ACEOpcode::CharacterList); Roster.WriteUInt32(0); Roster.WriteUInt32(1);
	Roster.WriteUInt32(12345); Roster.WriteString16L(TEXT("Returned")); Roster.WriteUInt32(0);
	Roster.WriteUInt32(0); Roster.WriteUInt32(11); Roster.WriteString16L(TEXT("fixture"));
	Session.HandleGameMessage(Roster.GetData());
	TestTrue(TEXT("Late roster completes logout on the same session"),
		Session.State == EACESessionState::CharacterSelect && !Session.IsLogOffPending() && Session.ClientId == 7);

	FACESession SilentPeer;
	SilentPeer.Creds.Host = TEXT("127.0.0.1");
	SilentPeer.Creds.Port = Peer->GetPort();
	SilentPeer.State = EACESessionState::InWorld;
	SilentPeer.LastServerPacketAt = Now - 180.;
	SilentPeer.LastTransportTickAt = FPlatformTime::Seconds();
	SilentPeer.MobileResumeGraceUntil = Now - 1.;
	SilentPeer.Tick(.016f);
	TestTrue(TEXT("Expired session reconnects after the reply window"), SilentPeer.State == EACESessionState::AwaitConnectRequest);
	return true;
}
#endif
