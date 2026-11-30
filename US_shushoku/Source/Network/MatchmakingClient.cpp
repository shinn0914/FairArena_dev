/**
 * @file MatchmakingClient.cpp
 * @brief MatchmakingClient の実装。
 */
#include "Network/MatchmakingClient.h"
#include "Net/SignKeys.h"
#include "Network/RelayRoute.h"
#include"App/Debug.h"
#include<cstring>
#include<chrono>

bool MatchmakingClient::Connect(const std::string& serverIp, uint16_t port)
{
	host = enet_host_create(nullptr, 1, 1, 0, 0);
	if (!host)
	{
		Debug::Log("[MatchmakingClient] ENetHost の作成に失敗しました");
		return false;
	}
	// Reconnect でも使うので覚えておく。中継のときは手元の橋の口になる
	if (!RelayRoute::Resolve(serverIp, port, address, trustDevKey)) return false;

	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] サーバーへの接続要求に失敗しました");
		return false;
	}
	// 接続と握手を合わせて最大 3 秒待つ
	if (WaitForHandshake(3000)) return true;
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

	// 参加券があれば後ろにそのまま付ける（B2c）。入口のパケットは後ろに足すだけなので、古いロビーは読み飛ばす
	std::vector<uint8_t> buf(sizeof(pkt) + ticket.size());
	std::memcpy(buf.data(), &pkt, sizeof(pkt));
	if (!ticket.empty()) std::memcpy(buf.data() + sizeof(pkt), ticket.data(), ticket.size());
	SecureSend(peer, channel, buf.data(), buf.size(), ENET_PACKET_FLAG_RELIABLE);
	Debug::Log("[MatchmakingClient] JoinQueue 送信 版: " + std::to_string(PROTOCOL_VERSION)
		+ " モード: " + std::to_string((int)mode) + (ticket.empty() ? " ゲスト" : " 参加券つき"));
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
			if (!channel.IsSecure())
			{
				// Reconnect()・BeginConnect() の握手。済んだら繋がった扱いにする
				if (HandleHello(event.packet->data, event.packet->dataLength))
				{
					connecting = false;
					connected = true;
					Debug::Log("[MatchmakingClient] ロビーとの握手が済みました（暗号化）");
				}
			}
			else if (SecureOpen(channel, event.packet) == SecureChannel::OpenResult::Ok)
			{
				DispatchPacket(event.packet->data, event.packet->dataLength);
			}
			// ほどけないもの（書き換え・送り直し）は捨てる
			enet_packet_destroy(event.packet);
			break;
		case ENET_EVENT_TYPE_CONNECT:
			// Reconnect()・BeginConnect() の接続が繋がった。握手が済むまでは繋いでいる途中
			SendHello();
			break;

		case ENET_EVENT_TYPE_DISCONNECT:
			// 繋ぎ直しの試みが届かなかったときも、ここに来る
			Debug::Log(event.data == LOBBY_BYE_RESTART
				? "[MatchmakingClient] ロビーが再起動するため切断されました"
				: "[MatchmakingClient] サーバーから切断されました");
			connected = false;
			connecting = false;
			peer = nullptr;
			channel.Reset();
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
		// サーバーに知らせてからピアを手放す。いきなり初期化するだけだと何も伝わらず、
		// サーバーは ENet が時間切れになるまで自分を列に残し、もう抜けたクライアント
		// （ESC、または MatchFound の後）と相手を組んでしまうことがあった。
		// disconnect_now は初期化する前に知らせを送り切る。ここではまだホストが
		// 生きている（呼ぶ側が後で壊す）。
		enet_peer_disconnect_now(peer, 0);
		peer = nullptr;
	}
	// ホストは呼ぶ側の持ち物なので、ここでは壊さない
	host = nullptr;
	connected = false;
	connecting = false;
	channel.Reset();
}

bool MatchmakingClient::IsConnected() const
{
	return connected;
}

bool MatchmakingClient::Connect(ENetHost* sharedHost, const std::string& serverIp, uint16_t port)
{
	host = sharedHost; // 外部のホストを借りる（破棄しない）

	// Reconnect でも使うので覚えておく。中継のときは手元の橋の口になる
	if (!RelayRoute::Resolve(serverIp, port, address, trustDevKey))
	{
		host = nullptr;
		return false;
	}

	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] サーバーへの接続要求に失敗しました");
		host = nullptr;
		return false;
	}

	// 接続と握手を合わせて最大 3 秒待つ
	if (WaitForHandshake(3000)) return true;

	Debug::Log("[MatchmakingClient] サーバーへの接続がタイムアウトしました");
	enet_peer_reset(peer);
	peer = nullptr;
	host = nullptr;
	return false;
}

bool MatchmakingClient::BeginConnect(ENetHost* sharedHost, const std::string& serverIp, uint16_t port)
{
	// 途中の試み（UDP で返事が無かった接続）は、何も送らずに捨てる
	if (peer)
	{
		enet_peer_reset(peer);
		peer = nullptr;
	}
	host = sharedHost; // 外部のホストを借りる（破棄しない）
	connected = false;
	connecting = false;
	channel.Reset();

	// Reconnect でも使うので覚えておく。中継のときは手元の橋の口になる
	if (!RelayRoute::Resolve(serverIp, port, address, trustDevKey))
	{
		host = nullptr;
		return false;
	}
	peer = enet_host_connect(host, &address, 1, 0);
	if (!peer)
	{
		Debug::Log("[MatchmakingClient] サーバーへの接続要求に失敗しました");
		host = nullptr;
		return false;
	}
	connecting = true;   // 握手が済むと、Update() の中で繋がった扱いになる
	return true;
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

void MatchmakingClient::SendHello()
{
	ClientHelloPacket hello{};
	if (channel.BeginClient(hello)) SendPlain(peer, &hello, sizeof(hello));
}

bool MatchmakingClient::HandleHello(const uint8_t* data, size_t size)
{
	if (size >= 1 && data[0] == (uint8_t)SecurePacketType::ServerHello)
	{
		// 本番の鍵と、127.0.0.1 のロビーなら開発用の鍵を信じる（中継の橋の 127.0.0.1 ではなく、本当のロビーの住所で決める）
		uint8_t trusted[MAX_TRUSTED_SIGN_KEYS][crypto_sign_PUBLICKEYBYTES];
		const size_t count = CollectTrustedSignKeys(trustDevKey, trusted, MAX_TRUSTED_SIGN_KEYS);
		const SecureChannel::HelloResult r = channel.FinishClient(data, size, trusted, count);
		if (r == SecureChannel::HelloResult::Ok) return true;
		if (r == SecureChannel::HelloResult::BadVersion)
		{
			uint16_t serverVer = 0;
			std::memcpy(&serverVer, data + 1, sizeof(serverVer));
			Debug::Log("[MatchmakingClient] ロビーの版が違います（v" + std::to_string(serverVer) + "）");
			helloRejected = true;
			if (onRejected) onRejected(REJECT_VERSION, serverVer, serverVer);
		}
		else
		{
			// 偽のロビー、または通り道で握手を差し替えられた
			Debug::Log("[MatchmakingClient] ロビーの署名を確かめられませんでした。つなぎません");
		}
		enet_peer_disconnect(peer, 0);
		return false;
	}
	// 版違い（新しいロビーが古いクライアントを断る）だけは暗号化されずに届く
	if (size >= 1 && (MatchPacketType)data[0] == MatchPacketType::Rejected)
	{
		helloRejected = true;
		DispatchPacket(data, size);
	}
	return false;
}

bool MatchmakingClient::WaitForHandshake(uint32_t timeoutMs)
{
	using namespace std::chrono;
	const auto until = steady_clock::now() + milliseconds(timeoutMs);
	helloRejected = false;
	bool done = false;
	ENetEvent event{};
	while (!done && !helloRejected)
	{
		const auto left = duration_cast<milliseconds>(until - steady_clock::now()).count();
		if (left <= 0 || enet_host_service(host, &event, (enet_uint32)left) <= 0) break;
		if (event.type == ENET_EVENT_TYPE_CONNECT)
		{
			SendHello();
		}
		else if (event.type == ENET_EVENT_TYPE_RECEIVE)
		{
			done = HandleHello(event.packet->data, event.packet->dataLength);
			enet_packet_destroy(event.packet);
		}
		else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
		{
			break;
		}
	}
	if (done)
	{
		connected = true;
		Debug::Log("[MatchmakingClient] サーバーに接続しました（暗号化）");
	}
	// 断られたときは true を返し、呼んだ側は onRejected の理由で畳む（JoinQueue は送られない）
	return done || helloRejected;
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
			// 短ければサーバーは版を送ってこない古いもの（0 で「分からない」）
			const uint16_t serverVer = (size < sizeof(pkt)) ? 0 : pkt.version;
			if (onRejected) onRejected(REJECT_VERSION, serverVer, serverVer);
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
			if (onRejected) onRejected(pkt.reason, pkt.minVersion, pkt.maxVersion);
		}
		break;

	default:
		break;
	}
}
