#pragma once
#include <enet/enet.h>
#include "Net/Migrate.h"

/**
 * @file MigrateEnet.h
 * @brief 引っ越し（N3）を ENet につなぐ部分。ENet のソースは変えず、enet.h に出ている値だけを使う。
 */

/// @brief 引っ越しのパケットを、ENet のホストと同じ口から送る（ENet の外の UDP）
template <class P> inline void SendMigrate(ENetHost* host, const ENetAddress& to, const P& p)
{
    ENetBuffer buf;
    buf.data = (void*)&p;
    buf.dataLength = sizeof(p);
    enet_socket_send(host->socket, &to, &buf, 1);
}

/**
 * @brief 返事の無い信頼パケットを、次の enet_host_service ですぐ送り直させる。
 *        ENet は届かないたびに送り直しの待ちを倍にする（protocol.c の enet_protocol_check_timeouts）。
 *        RTT 25ms なら 45→90→180→…→1440ms と伸び、数秒の途切れの後は、通信が戻っても次の送り直しまで秒単位で待つ。
 *        その間は、後ろの試合の状態（信頼しないパケット）も、前の信頼パケットを待って ENet が渡さない。
 *        待ちを 0 にすると次の enet_host_service で送り直し、そのとき今の RTT から待ちを測り直す
 *        （enet_protocol_check_outgoing_commands が、0 なら入れ直す）。
 */
inline void KickReliableResends(ENetHost* host, ENetPeer* peer)
{
    for (ENetListIterator it = enet_list_begin(&peer->sentReliableCommands);
        it != enet_list_end(&peer->sentReliableCommands); it = enet_list_next(it))
        ((ENetOutgoingCommand*)it)->roundTripTimeout = 0;
    peer->nextTimeout = host->serviceTime;
}

/**
 * @brief 試験用：ENet のホストの UDP の口を作り直す（NAT の外向きのポートが変わったまね）。
 *        ENet の接続はそのまま残るので、サーバーには同じ接続が別のポートから届く。引っ越しで続くかを確かめる。
 *        設定は enet_host_create と同じ。住所を決めずに作ったホストと同じく、最初に送るときに空いているポートが付く
 */
inline bool RebindHostSocket(ENetHost* host)
{
    ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (s == ENET_SOCKET_NULL) return false;
    enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
    enet_socket_set_option(s, ENET_SOCKOPT_BROADCAST, 1);
    enet_socket_set_option(s, ENET_SOCKOPT_RCVBUF, ENET_HOST_RECEIVE_BUFFER_SIZE);
    enet_socket_set_option(s, ENET_SOCKOPT_SNDBUF, ENET_HOST_SEND_BUFFER_SIZE);
    enet_socket_destroy(host->socket);
    host->socket = s;
    return true;
}

/**
 * @class MigrateClient
 * @brief クライアントの引っ越しを ENet につなぐ（クライアントの NetworkManager とボットで使う）。
 *        Begin で鍵と席を覚え、毎フレーム Update を呼ぶ。問いは ENet の intercept から AnswerChallenge に渡す
 */
class MigrateClient
{
public:
    enum class Event { None, Started, Recovered, GaveUp };

    /// @brief 試合が始まった（GameStart・ResumeSession）。握手で作った鍵と、自分の席を覚える
    void Begin(const SecureChannel& channel, uint64_t sessionID, uint8_t slot)
    {
        uint8_t key[MIGRATE_KEY_BYTES];
        if (channel.MigrateKey(key)) st.Begin(key, sessionID, slot);
        else st.Reset();
        sodium_memzero(key, sizeof(key));
    }

    /// @brief 切れた・つなぎ直した
    void Reset() { st.Reset(); }

    /// @brief 返事が止まる前でも確かめてほしい（ネットワークが変わった・中継を開き直した）。試合の間だけ効く
    void Request() { if (st.ready) st.requested = true; }

    /// @brief 試合のパケットが届いたら呼ぶ
    void NoteReceived() { st.received = true; }

    bool IsActive() const { return st.active; }

    /// @brief 最後の引っ越しを、頼まれて始めたか（返事が止まる前。中継を開き直した・ネットワークが変わった）
    bool StartedByRequest() const { return byRequest; }

    /// @brief 始めてからの時間（Recovered・GaveUp の後は、そこまでの時間）
    double ElapsedMs() const { return elapsedMs; }

    /// @brief 毎フレーム、enet_host_service の後で呼ぶ。GaveUp なら、呼ぶ側が接続を切って A2 の再接続へ進む
    Event Update(ENetHost* host, ENetPeer* peer)
    {
        if (!host || !peer || peer->state != ENET_PEER_STATE_CONNECTED) return Event::None;
        // ENet の時計（peer->lastReceiveTime と同じ）で比べる
        const double now = (double)enet_time_get();
        const MigrateClientActions a = StepMigrateClient(st, now, (double)peer->lastReceiveTime);
        if (a.sendRequest) SendMigrate(host, peer->address, a.request);
        if (a.kick) KickReliableResends(host, peer);
        if (a.started) byRequest = a.byRequest;
        if (a.started || st.active || a.recovered || a.gaveUp) elapsedMs = now - st.startMs;
        if (a.gaveUp) return Event::GaveUp;
        if (a.recovered) return Event::Recovered;
        if (a.started) return Event::Started;
        return Event::None;
    }

    /// @brief intercept から（届いた UDP が問いのとき）。サーバーからの自分あての問いなら答えて true
    bool AnswerChallenge(ENetHost* host, ENetPeer* peer)
    {
        if (!peer || host->receivedDataLength != sizeof(MigrateChallengePacket)) return false;
        // 問いは、こちらがつないでいる住所（サーバー、中継なら手元の橋）から来たものだけ
        if (host->receivedAddress.host != peer->address.host || host->receivedAddress.port != peer->address.port) return false;
        MigrateChallengePacket c{};
        std::memcpy(&c, host->receivedData, sizeof(c));
        MigrateResponsePacket r{};
        if (!AnswerMigrateChallenge(st, c, r)) return false;
        SendMigrate(host, peer->address, r);
        return true;
    }

private:
    MigrateClientState st;
    double elapsedMs = 0.0;
    bool   byRequest = false;
};
