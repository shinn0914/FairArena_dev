/**
 * @file MatchmakingClient.cpp
 * @brief MatchmakingClient の実装。
 */
#include "Network/MatchmakingClient.h"
#include"App/Debug.h"
#include<cstring>

bool MatchmakingClient::Connect(const std::string& serverIp, uint16_t port)
{
	host = enet_host_create(nullptr, 1, 1, 0, 0);
	if (!host)
	{
		Debug::Log("[MatchmakingClient] ENetHost の作成に失敗しました");
		return false;
	}
	ENetAddress address{};
	enet_address_set_host(&address, serverIp.c_str());
	address.port = port;

	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] サーバーへの接続要求に失敗しました");
		return false;
	}
	// 接続確立を最大 3 秒待つ
	ENetEvent event{};
	if (enet_host_service(host, &event, 3000) > 0
		&& event.type == ENET_EVENT_TYPE_CONNECT)
	{
		connected = true;
		Debug::Log("[MatchmakingClient] サーバーに接続しました");
		return true;
	}
	Debug::Log("[MatchmakingClient] サーバーへの接続がタイムアウトしました");
	enet_peer_reset(peer);
	peer = nullptr;
	return false;
}

void MatchmakingClient::JoinQueue(uint16_t listenPort)
{
	if (!connected) return;

	JoinQueuePacket pkt{};
	pkt.port = listenPort;

	ENetPacket* enetPkt = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);

	enet_peer_send(peer, 0, enetPkt);
	Debug::Log("[MatchmakingClient] JoinQueue 送信 ポート: " + std::to_string(listenPort));
}

void MatchmakingClient::Update()
{
	if (!host) return;

	ENetEvent event{};
	while(enet_host_service(host, &event, 0) > 0)
	{
		switch (event.type)
		{
		case ENET_EVENT_TYPE_RECEIVE:
			DispatchPacket(reinterpret_cast<const uint8_t*>(event.packet->data),
				event.packet->dataLength);
			enet_packet_destroy(event.packet);
			break;
		case ENET_EVENT_TYPE_DISCONNECT:
			Debug::Log("[MatchmakingClient] サーバーから切断されました");
			connected = false;
			peer = nullptr;
			break;

		default:
			break;
		}
	}
}

void MatchmakingClient::Disconnect()
{
	if (peer)
	{
		// Tell the server, then drop the peer. A bare reset said nothing, so the
		// server kept us in the queue until ENet timed out and could pair the
		// opponent with a client that had already left (ESC, or after MatchFound).
		// disconnect_now flushes the notice before resetting; the host is still
		// alive here (the caller destroys it afterwards).
		enet_peer_disconnect_now(peer, 0);
		peer = nullptr;
	}
	// host is owned by the caller, do not destroy it here
	host = nullptr;
	connected = false;
}

bool MatchmakingClient::IsConnected() const
{
	return connected;
}

bool MatchmakingClient::Connect(ENetHost* sharedHost, const std::string& serverIp, uint16_t port)
{
	host = sharedHost; // 外部のホストを借りる（破棄しない）

	ENetAddress address{};
	enet_address_set_host(&address, serverIp.c_str());
	address.port = port;

	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] サーバーへの接続要求に失敗しました");
		host = nullptr;
		return false;
	}

	ENetEvent event{};
	if (enet_host_service(host, &event, 3000) > 0
		&& event.type == ENET_EVENT_TYPE_CONNECT)
	{
		connected = true;
		Debug::Log("[MatchmakingClient] サーバーに接続しました");
		return true;
	}

	Debug::Log("[MatchmakingClient] サーバーへの接続がタイムアウトしました");
	enet_peer_reset(peer);
	peer = nullptr;
	host = nullptr;
	return false;
}

void MatchmakingClient::DispatchPacket(const uint8_t* data, size_t size)
{
	if (size < 1) return;

	auto type = static_cast<MatchPacketType>(data[0]);

	switch (type)
	{
	case MatchPacketType::MatchFound:
		if (size >= sizeof(MatchFoundPacket) && onMatchFound)
		{
			MatchFoundPacket pkt{};
			std::memcpy(&pkt, data, sizeof(pkt));
			Debug::Log("[MatchmakingClient] MatchFound 受信");
			onMatchFound(pkt);
		}
		break;

	default:
		break;
	}
}
