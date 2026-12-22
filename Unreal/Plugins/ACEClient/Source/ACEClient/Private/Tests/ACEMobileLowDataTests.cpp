#if WITH_DEV_AUTOMATION_TESTS
#include "ACESession.h"
#include "Common/UdpSocketBuilder.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Mobile/ACEMobileSettings.h"
#include "Sockets.h"
#include "SocketSubsystem.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FACEMobileLowDataTest, "ACE.Network.MobileLowData",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FACEMobileLowDataTest::RunTest(const FString&)
{
	auto* Settings = NewObject<UACEMobileSettings>();
	Settings->LowDataMode = EACELowDataMode::Off;
	TestFalse(TEXT("Off uses normal traffic on cellular"), Settings->UsesLowData(ENetworkConnectionType::Cell));
	Settings->LowDataMode = EACELowDataMode::Cellular;
	TestTrue(TEXT("Active on cellular"), Settings->UsesLowData(ENetworkConnectionType::Cell));
	TestTrue(TEXT("Unidentified route protects the mobile allowance"), Settings->UsesLowData(ENetworkConnectionType::Unknown));
	TestFalse(TEXT("Wi-Fi uses normal traffic"), Settings->UsesLowData(ENetworkConnectionType::WiFi));
	TestFalse(TEXT("Ethernet uses normal traffic"), Settings->UsesLowData(ENetworkConnectionType::Ethernet));
	Settings->LowDataMode = EACELowDataMode::Always;
	TestTrue(TEXT("Always covers Wi-Fi hotspots"), Settings->UsesLowData(ENetworkConnectionType::WiFi));

	ISocketSubsystem* Sockets = ISocketSubsystem::Get();
	for (bool bMoving : {false, true})
	for (bool bLowData : {false, true})
	{
		FSocket* Peer = FUdpSocketBuilder(TEXT("Data usage peer")).AsNonBlocking().BoundToPort(0).Build();
		ON_SCOPE_EXIT { if (Peer) Sockets->DestroySocket(Peer); };
		if (!TestNotNull(TEXT("Loopback listener"), Peer)) return false;
		auto Address = Sockets->CreateInternetAddr();
		Address->SetIp(0x7f000001);
		Address->SetPort(Peer->GetPortNo());
		FACESession Session;
		Session.SocketC2S = FUdpSocketBuilder(TEXT("Data usage send")).AsNonBlocking().BoundToPort(0).Build();
		Session.SocketS2C = FUdpSocketBuilder(TEXT("Data usage receive")).AsNonBlocking().BoundToPort(0).Build();
		if (!Session.SocketC2S || !Session.SocketS2C) return false;
		Session.ServerC2SAddr = Session.ServerS2CAddr = Address;
		Session.State = EACESessionState::InWorld;
		Session.IssacClient = MakeUnique<FACEIsaac>(1);
		Session.PlayerGuid = 7;
		Session.PlayerPosition.CellId = 0x12340100;
		Session.LastReportedPosition = Session.PlayerPosition;
		Session.bHaveReportedPosition = Session.bLastReportedContact = true;
		Session.LastPacketFeedbackAt = Session.LastReceivePortKeepaliveAt = 100.;
		Session.ReceivePortKeepaliveInterval = 20.;
		// Simulate one minute of phone transport. While walking, model a fresh
		// server receipt every second and a one-metre step at the same cadence.
		int32 Acks = 0, Echos = 0, Keepalives = 0, Positions = 0, Bytes = 0;
		for (int32 Second = 1; Second <= 60; ++Second)
		{
			const double Now = 100. + Second;
			if (bMoving)
			{
				Session.PlayerPosition.Location.X += 1.;
				Session.HighestServerSequence = ++Session.LastReceivedPacketSequence;
			}
			Session.MaintainReceivePort(Now);
			Session.SendPacketFeedback(Now, bLowData);
			Session.TickEcho(1.f, Now, bLowData);
			Session.TickPositionReporting(1.f);
		}
		auto From = Sockets->CreateInternetAddr();
		uint8 Packet[256];
		while (Peer->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(50)))
		{
			int32 Read = 0;
			if (!Peer->RecvFrom(Packet, sizeof(Packet), Read, *From) || Read < 20) return false;
			Bytes += Read;
			FACEBinaryReader R(Packet, Read);
			R.ReadUInt32();
			const auto Flags = static_cast<EACEPacketHeaderFlags>(R.ReadUInt32());
			if (Flags == EACEPacketHeaderFlags::AckSequence) ++Acks;
			else if (Flags == EACEPacketHeaderFlags::CICMDCommand) ++Keepalives;
			else if (EnumHasAnyFlags(Flags, EACEPacketHeaderFlags::EchoRequest)) ++Echos;
			else if (EnumHasAnyFlags(Flags, EACEPacketHeaderFlags::BlobFragments)) ++Positions;
			else AddError(TEXT("Unexpected datagram in the data usage fixture"));
		}
		TestEqual(TEXT("New receipts keep their normal ACK cadence"), Acks, bLowData && !bMoving ? 8 : 30);
		TestEqual(TEXT("Echo requests per minute"), Echos, bLowData ? 5 : 20);
		TestEqual(TEXT("Receive-port mapping stays live"), Keepalives, 3);
		TestEqual(TEXT("All changed walking positions reported"), Positions, bMoving ? 60 : 0);
		AddInfo(FString::Printf(TEXT("%s, low data %s: %d outgoing UDP datagrams, %d payload bytes in one simulated minute"),
			bMoving ? TEXT("Walking") : TEXT("Idle"), bLowData ? TEXT("on") : TEXT("off"), Acks + Echos + Keepalives + Positions, Bytes));

		Session.HighestServerSequence = Session.LastReceivedPacketSequence + 2;
		Session.SendPacketFeedback(160.61, bLowData);
		TestTrue(TEXT("Gaps still trigger a prompt retransmission request"),
			Session.RequestedS2CPackets.Contains(Session.LastReceivedPacketSequence + 1));
	}
	return true;
}
#endif
