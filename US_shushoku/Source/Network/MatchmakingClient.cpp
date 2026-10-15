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
	address = ENetAddress{};   // Reconnect でも使うので覚えておく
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

void MatchmakingClient::JoinQueue(GameMode mode)
{
	if (!connected) return;

	JoinQueuePacket pkt{};   // 版番号は初期値（PROTOCOL_VERSION）
	pkt.mode = mode;

	ENetPacket* enetPkt = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);

	enet_peer_send(peer, 0, enetPkt);
	Debug::Log("[MatchmakingClient] JoinQueue 送信 版: " + std::to_string(PROTOCOL_VERSION)
		+ " モード: " + std::to_string((int)mode));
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
		case ENET_EVENT_TYPE_CONNECT:
			// Reconnect() の接続が繋がった
			connecting = false;
			connected = true;
			Debug::Log("[MatchmakingClient] ロビーに繋ぎ直しました");
			break;

		case ENET_EVENT_TYPE_DISCONNECT:
			// 繋ぎ直しの試みが届かなかったときも、ここに来る
			Debug::Log(event.data == LOBBY_BYE_RESTART
				? "[MatchmakingClient] ロビーが再起動するため切断されました"
				: "[MatchmakingClient] サーバーから切断されました");
			connected = false;
			connecting = false;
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
	connecting = false;
}

bool MatchmakingClient::IsConnected() const
{
	return connected;
}

bool MatchmakingClient::Connect(ENetHost* sharedHost, const std::string& serverIp, uint16_t port)
{
	host = sharedHost; // 外部のホストを借りる（破棄しない）

	address = ENetAddress{};   // Reconnect でも使うので覚えておく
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

bool MatchmakingClient::Reconnect()
{
	if (!host) return false;

	// 前の接続は切断の知らせで外れているので、ホストの1つだけの枠がまた使える
	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] 繋ぎ直しの要求に失敗しました");
		return false;
	}
	connecting = true;
	connected = false;
	Debug::Log("[MatchmakingClient] ロビーへ繋ぎ直しています");
	return true;
}

void MatchmakingClient::DispatchPacket(const uint8_t* data, size_t size)
{
	if (size < 1) return;

	auto type = static_cast<MatchPacketType>(data[0]);

	switch (type)
	{
	case MatchPacketType::MatchFound:
	{
		// 入口のパケットは後ろに欄を足すだけなので、知っている長さ以上なら読む。
		// 短い、または版が違うのは古いサーバー（EC2 への入れ忘れ）。繋がずに止める
		MatchFoundPacket pkt{};
		if (size >= sizeof(pkt)) std::memcpy(&pkt, data, sizeof(pkt));
		if (size < sizeof(pkt) || pkt.version != PROTOCOL_VERSION)
		{
			Debug::Log(size < sizeof(pkt)
				? "[MatchmakingClient] MatchFound が短すぎます（" + std::to_string(size)
				+ "B）。サーバーが古い可能性があります"
				: "[MatchmakingClient] MatchFound の版が違います（v" + std::to_string(pkt.version)
				+ "）。サーバーが古い可能性があります");
			if (onRejected) onRejected(REJECT_VERSION);
			break;
		}
		Debug::Log("[MatchmakingClient] MatchFound 受信");
		if (onMatchFound) onMatchFound(pkt);
		break;
	}

	case MatchPacketType::Rejected:
		if (size >= sizeof(RejectedPacket))
		{
			RejectedPacket pkt{};
			std::memcpy(&pkt, data, sizeof(pkt));
			Debug::Log("[MatchmakingClient] 並ぶのを断られました 理由: " + std::to_string(pkt.reason)
				+ " サーバーの受け付ける版: v" + std::to_string(pkt.minVersion)
				+ "〜v" + std::to_string(pkt.maxVersion)
				+ " こちら: v" + std::to_string(PROTOCOL_VERSION));
			if (onRejected) onRejected(pkt.reason);
		}
		break;

	default:
		break;
	}
}
