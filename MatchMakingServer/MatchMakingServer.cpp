/**
 * @file MatchMakingServer.cpp
 * @brief マッチメイカーのエントリーポイント。Linux 対応版。
 *        S1a の間は、クライアントの受付（UDP 7778）も兼ねる。S1b でロビー（LobbyServer）へ分ける。
 *
 *        ・ゲームサーバーは 127.0.0.1:7790 へ TCP で常時接続し、名乗り出て、毎秒空き状況を知らせる（登録簿）
 *        ・2人そろったら、いちばん空いているゲームサーバーを選んで予約を送る。返事は待たずにループを回す
 *        ・予約が通ったら MatchFound（ゲームサーバーのポート入り）を送る。断られたら別のゲームサーバーで予約し直す
 *        ・置き場所が見つからないまま 10 秒たったら、2人に Rejected（サーバーなし）を送る
 *        ・exe の隣に maintenance.flag があるあいだは受付停止（並ぶ前に Rejected（メンテナンス）を返す）
 */
#include "Link/TcpLink.h"   // winsock2.h を enet より先に読む
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <cstring>
#include <algorithm>   // std::remove_if
#include <chrono>      // 計測用
#include <cstdio>      // printf / fflush
#include <random>
#include <memory>
#include <string>
#include <filesystem>
#include "Net/MatchPackets.h"
#include "Net/MatchPacketType.h"
#include "Link/ServiceMessages.h"

 /// @brief セッション用トークンを作る。決定論シムの NetRand は
 ///        シードから予測できるので使わない（スロット乗っ取りを防ぐ）。
static uint64_t MakeToken()
{
    static std::mt19937_64 rng(std::random_device{}());
    return rng();
}

/// @brief クライアント向け ENet リスンポート
static constexpr uint16_t MATCHMAKING_PORT = 7778;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 400;

/// @brief 受け付けるクライアントの最小の版。S4 で古い版を残すときは、ここを下げる
static constexpr uint16_t MIN_CLIENT_VERSION = PROTOCOL_VERSION;

/// @brief 置き場所が見つからないまま、これだけ待ったら断る。ゲームサーバーが落ちてから
///        systemd が起動し直し、名乗り出るまでの数秒は「探しています」の中に収める
static constexpr double PLACE_GIVEUP_MS = 10000.0;

/// @brief 予約の返事を待つ上限。過ぎたら別のゲームサーバーで予約し直す
static constexpr double RESERVE_TIMEOUT_MS = 2000.0;

/// @brief 断られたゲームサーバーにもう一度頼むまでの間隔（満員が空くこともある）
static constexpr double RETRY_TRIED_MS = 1000.0;

static std::atomic<bool>     g_running = true;

/// @brief セッション ID の上位32bit。起動した時刻（秒）を入れ、マッチングを
///        再起動しても、ゲームサーバーに残っている前の試合と番号が重ならないようにする
static uint64_t              g_sessionEpoch = 0;
/// @brief セッション ID の下位32bit（通し番号）
static std::atomic<uint32_t> g_sessionSeq = 1;

static uint64_t NextSessionID()
{
    return (g_sessionEpoch << 32) | (uint64_t)g_sessionSeq.fetch_add(1);
}

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/**
 * @struct ClientInfo
 * @brief 接続してきたクライアントの情報。
 */
struct ClientInfo
{
    ENetPeer* peer;
    bool      ready;
    GameMode  mode = GameMode::Duel;   ///< 並んだモード（待ち行列を分けるのは S4）
    bool      placing = false;         ///< 組み合わせ済みで置き場所を探している。新しい組み合わせには入れない
};

/**
 * @struct GameServerEntry
 * @brief 登録簿の1行（DB 設計図の SERVER 表にあたる）。
 */
struct GameServerEntry
{
    std::unique_ptr<TcpLink::Conn> link;
    bool     helloOk = false;      ///< 版を確かめた
    bool     registered = false;   ///< Register を受け付けた
    bool     dead = false;         ///< 切れた。ループの最後にまとめて消す
    uint16_t id = 0;
    uint16_t clientVersion = 0;
    uint32_t buildHash = 0;
    uint16_t gamePort = 0;
    uint32_t publicHost = 0;
    uint16_t capacity = 0;
    uint8_t  modeMask = 0;
    // 毎秒の Load（DB 設計図の SERVER_METRIC にあたる）
    uint16_t sessions = 0, pending = 0, players = 0;
    bool     accepting = false;
    float    loopHz = 0.0f, workAvgMs = 0.0f, kbOut = 0.0f;
    uint16_t acceptedSinceLoad = 0;   ///< 予約が通ったが、まだ Load の数に出ていない分
    double   lastPingMs = 0.0;
};

/**
 * @struct Placement
 * @brief 組み合わせはできたが、まだ置き場所（ゲームサーバー）が決まっていない試合。
 */
struct Placement
{
    uint64_t  sessionID = 0;
    GameMode  mode = GameMode::Duel;
    int       seats = 0;
    ENetPeer* peers[MAX_PLAYERS] = {};
    uint32_t  peerIds[MAX_PLAYERS] = {};   ///< ENetPeer は使い回されるので connectID でも本人か確かめる
    uint64_t  tokens[MAX_PLAYERS] = {};
    uint16_t  serverId = 0;                ///< 予約を送って返事待ちのゲームサーバー（0 = 送っていない）
    double    sentMs = 0.0;
    double    firstMs = 0.0;               ///< 組み合わせができた時刻（ここから 10 秒で断る）
    std::vector<uint16_t> tried;           ///< 断られた・返事が無かったゲームサーバー
    double    triedResetMs = 0.0;
    bool      done = false;                ///< 送り終えた・断った。ループの最後にまとめて消す
};

/// @brief 版ごとに、最初に名乗り出たゲームサーバーの決定論のハッシュ
struct ExpectedHash { uint16_t version; uint32_t hash; };

/// @brief 並ぶのを断る。理由と、受け付ける版の範囲を伝えてから切る
static void Reject(ENetPeer* peer, uint8_t reason)
{
    RejectedPacket rj{};
    rj.reason = reason;
    rj.minVersion = MIN_CLIENT_VERSION;
    rj.maxVersion = PROTOCOL_VERSION;
    enet_peer_send(peer, 0, enet_packet_create(&rj, sizeof(rj), ENET_PACKET_FLAG_RELIABLE));
    enet_peer_disconnect_later(peer, 0);
}

/// @brief exe と同じフォルダーの maintenance.flag。systemd は作業フォルダーを決めないので exe の隣を見る
static std::filesystem::path MaintenanceFlagPath()
{
    std::filesystem::path exe;
#ifdef _WIN32
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    exe = buf;
#else
    std::error_code ec;
    exe = std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
    return exe.parent_path() / "maintenance.flag";
}

static bool PeerAlive(ENetPeer* p, uint32_t id)
{
    return p && p->state == ENET_PEER_STATE_CONNECTED && p->connectID == id;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    bool bindLoopback = false;   ///< ローカル試験用：127.0.0.1 だけで待ち受ける
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--bind-loopback") bindLoopback = true;

    if (enet_initialize() != 0)
    {
        std::cerr << "[MatchmakingServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    if (bindLoopback) enet_address_set_host(&address, "127.0.0.1");
    address.port = MATCHMAKING_PORT;

    ENetHost* server = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[MatchmakingServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }

    // ゲームサーバーからの常時接続を受ける口（127.0.0.1 だけ）
    TcpLink::Listener listener;
    if (!listener.Open(MATCHMAKER_LINK_PORT))
    {
        std::cerr << "[MatchmakingServer] 中の連絡口（TCP " << MATCHMAKER_LINK_PORT << "）を開けません\n";
        enet_host_destroy(server);
        enet_deinitialize();
        return 1;
    }

    // セッション ID の上位に、起動した時刻（秒）を入れる
    g_sessionEpoch = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() & 0xFFFFFFFFu;

    const std::filesystem::path flagPath = MaintenanceFlagPath();

    std::cout << "[MatchmakingServer] 起動完了 ポート: " << MATCHMAKING_PORT << "\n";
    std::cout << "[MatchmakingServer] protocol v" << MIN_CLIENT_VERSION << "〜v" << PROTOCOL_VERSION
        << " を受け付ける\n";
    std::cout << "[MatchmakingServer] 中の連絡口: 127.0.0.1:" << MATCHMAKER_LINK_PORT
        << " (内部の版 v" << INTERNAL_VERSION << ")\n";
    std::cout << "[MatchmakingServer] 受付停止の印: " << flagPath.u8string() << "\n";

    std::vector<ClientInfo>      waitingClients;
    std::vector<GameServerEntry> servers;
    std::vector<Placement>       placements;
    std::vector<ExpectedHash>    expectedHashes;
    uint16_t nextServerId = 1;
    bool     maintenance = false;
    double   lastFlagCheckMs = 0.0;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto   statLast = clk::now();
    int    statLoops = 0, statMatches = 0, statFailed = 0;

    auto FindServer = [&](uint16_t id) -> GameServerEntry* {
        for (auto& e : servers) if (e.id == id && e.registered && !e.dead) return &e;
        return nullptr;
        };
    // 返事待ちの予約も「使っている」に数える（Load が届くまでの二重割り当てを防ぐ）
    auto Busy = [&](const GameServerEntry& e) -> int {
        int n = e.sessions + e.pending + e.acceptedSinceLoad;
        for (const auto& p : placements) if (!p.done && p.serverId == e.id) ++n;
        return n;
        };
    // いちばん空いているゲームサーバー。版・モード・受付中・定員を満たし、断られていない所から選ぶ
    auto PickServer = [&](const Placement& p) -> GameServerEntry* {
        GameServerEntry* best = nullptr;
        double bestRatio = 2.0;
        for (auto& e : servers)
        {
            if (!e.registered || e.dead || !e.accepting || e.capacity == 0) continue;
            if (e.clientVersion != PROTOCOL_VERSION) continue;   // S4 で並び券の版と照らす
            if ((e.modeMask & (1u << (unsigned)p.mode)) == 0) continue;
            if (std::find(p.tried.begin(), p.tried.end(), e.id) != p.tried.end()) continue;
            int busy = Busy(e);
            if (busy >= e.capacity) continue;
            double ratio = (double)busy / (double)e.capacity;
            if (ratio < bestRatio) { bestRatio = ratio; best = &e; }
        }
        return best;
        };

    while (g_running)
    {
        double now = NowMs();

        // ===== 受付停止の印（1秒ごとに見る） =====
        if (now - lastFlagCheckMs >= 1000.0)
        {
            lastFlagCheckMs = now;
            std::error_code ec;
            bool flag = std::filesystem::exists(flagPath, ec);
            if (flag != maintenance)
            {
                maintenance = flag;
                std::cout << (maintenance ? "[MatchmakingServer] 受付停止（maintenance.flag あり）\n"
                    : "[MatchmakingServer] 受付再開\n");
                if (maintenance)
                {
                    // 並んでいる人にも知らせる。置き場所を探している組み合わせは、そのまま始める
                    for (auto& c : waitingClients)
                        if (c.ready && !c.placing) { Reject(c.peer, REJECT_MAINTENANCE); c.ready = false; }
                }
            }
        }

        // ===== クライアント（ENet） =====
        ENetEvent event{};
        // タイムアウト0：今キューにあるイベントだけ捌いて必ず抜ける。
        // 10ms待ちにすると到着が続く限り抜けられず、マッチング処理が飢餓状態になる。
        while (enet_host_service(server, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[MatchmakingServer] クライアント接続\n";
                waitingClients.push_back({ event.peer, false });
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                const uint8_t* d = event.packet->data;
                const size_t   n = event.packet->dataLength;
                if (n >= 1 && (MatchPacketType)d[0] == MatchPacketType::JoinQueue)
                {
                    // 版番号は種類の直後。審査版のクライアントはここに 0（未使用の port）を入れている。
                    // 入口のパケットは後ろに欄を足すだけなので、知っている長さ以上なら読む
                    uint16_t ver = 0;
                    if (n >= 1 + sizeof(uint16_t)) std::memcpy(&ver, d + 1, sizeof(ver));

                    JoinQueuePacket pkt{};
                    uint8_t reject = 0xFF;   // 0xFF = 受け付ける
                    if (ver < MIN_CLIENT_VERSION || ver > PROTOCOL_VERSION || n < sizeof(JoinQueuePacket))
                        reject = REJECT_VERSION;
                    else
                    {
                        std::memcpy(&pkt, d, sizeof(pkt));
                        // 2対2と4人戦は、試合のルール（step2）とモードの選択（step3）ができてから開ける
                        if (pkt.mode != GameMode::Duel) reject = REJECT_MODE;
                        else if (maintenance) reject = REJECT_MAINTENANCE;
                    }

                    if (reject != 0xFF)
                    {
                        Reject(event.peer, reject);
                        std::cout << "[MatchmakingServer] JoinQueue 拒否 理由=" << (int)reject
                            << " 版=" << ver << " (" << n << "B)\n";
                    }
                    else
                    {
                        for (auto& c : waitingClients)
                        {
                            if (c.peer == event.peer)
                            {
                                c.ready = true;
                                c.mode = pkt.mode;
                                std::cout << "[MatchmakingServer] JoinQueue 受信 版=" << ver << "\n";
                                break;
                            }
                        }
                    }
                }
                enet_packet_destroy(event.packet);
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                std::cout << "[MatchmakingServer] クライアント切断\n";
                waitingClients.erase(
                    std::remove_if(waitingClients.begin(), waitingClients.end(),
                        [&](const ClientInfo& c) { return c.peer == event.peer; }),
                    waitingClients.end());
            }
        }

        // ===== ゲームサーバー（TCP の常時接続） =====
        for (TcpLink::Socket s; (s = listener.Accept()) != TcpLink::BAD_SOCKET; )
        {
            GameServerEntry e;
            e.link = std::make_unique<TcpLink::Conn>();
            e.link->Attach(s, now);
            e.lastPingMs = now;
            servers.push_back(std::move(e));
        }

        for (auto& e : servers)
        {
            if (e.dead) continue;
            e.link->Poll(now, [&](uint8_t type, const uint8_t* body, size_t size)
                {
                    SvcType t = (SvcType)type;
                    if (!e.helloOk)
                    {
                        // 最初は必ず Hello。版が違えば理由を伝えて切る
                        SvcHello h{};
                        bool ok = (t == SvcType::Hello && size >= sizeof(h));
                        if (ok) std::memcpy(&h, body, sizeof(h));
                        uint8_t reason = !ok ? SVC_BAD_MESSAGE
                            : (h.internalVersion != INTERNAL_VERSION) ? SVC_BAD_VERSION : SVC_OK;
                        if (reason != SVC_OK)
                        {
                            SvcHelloAck ack{ 0, reason };
                            e.link->SendMsg((uint8_t)SvcType::HelloAck, ack, now);
                            e.link->Flush();
                            e.link->Close();
                            std::cout << "[MatchmakingServer] 中の接続を断りました 理由=" << (int)reason << "\n";
                            return;
                        }
                        e.helloOk = true;
                        e.buildHash = h.buildHash;
                        return;
                    }

                    switch (t)
                    {
                    case SvcType::Register:
                    {
                        if (size < sizeof(SvcRegister)) break;
                        SvcRegister r{}; std::memcpy(&r, body, sizeof(r));
                        // 同じ版のゲームサーバーは、決定論のハッシュがそろっていなければ受け付けない
                        uint8_t reason = SVC_OK;
                        bool known = false;
                        for (const auto& x : expectedHashes)
                        {
                            if (x.version != r.clientVersion) continue;
                            known = true;
                            if (x.hash != e.buildHash) reason = SVC_BAD_HASH;
                        }
                        if (!known) expectedHashes.push_back({ r.clientVersion, e.buildHash });

                        SvcRegisterAck ack{};
                        if (reason != SVC_OK)
                        {
                            ack.accepted = 0; ack.reason = reason;
                            e.link->SendMsg((uint8_t)SvcType::RegisterAck, ack, now);
                            e.link->Flush();
                            e.link->Close();
                            std::cout << "[MatchmakingServer] ゲームサーバーの登録を断りました ポート="
                                << r.gamePort << " 理由=" << (int)reason << "\n";
                            break;
                        }
                        e.registered = true;
                        e.id = nextServerId++;
                        e.clientVersion = r.clientVersion;
                        e.gamePort = r.gamePort;
                        e.publicHost = r.publicHost;
                        e.capacity = r.capacity;
                        e.modeMask = r.modeMask;
                        ack.accepted = 1; ack.reason = SVC_OK; ack.serverId = e.id;
                        e.link->SendMsg((uint8_t)SvcType::RegisterAck, ack, now);
                        char hash[16]; std::snprintf(hash, sizeof(hash), "%08X", e.buildHash);
                        std::cout << "[MatchmakingServer] ゲームサーバー登録 番号=" << e.id
                            << " ポート=" << e.gamePort << " 定員=" << e.capacity
                            << " 版=" << e.clientVersion << " ハッシュ=" << hash << "\n";
                        break;
                    }
                    case SvcType::Load:
                    {
                        if (size < sizeof(SvcLoad)) break;
                        SvcLoad ld{}; std::memcpy(&ld, body, sizeof(ld));
                        e.sessions = ld.sessions;
                        e.pending = ld.pending;
                        e.players = ld.players;
                        e.accepting = (ld.accepting != 0);
                        e.loopHz = ld.loopHz; e.workAvgMs = ld.workAvgMs; e.kbOut = ld.kbOutPerSec;
                        e.acceptedSinceLoad = 0;   // 受け付けた予約は、もう pending に数えられている
                        break;
                    }
                    case SvcType::ReserveResult:
                    {
                        if (size < sizeof(SvcReserveResult)) break;
                        SvcReserveResult rr{}; std::memcpy(&rr, body, sizeof(rr));
                        Placement* pl = nullptr;
                        for (auto& p : placements)
                            if (!p.done && p.sessionID == rr.sessionID && p.serverId == e.id) { pl = &p; break; }
                        if (!pl) break;   // 取り消した組み合わせの返事。予約はゲームサーバーで期限切れになる

                        if (!rr.accepted)
                        {
                            std::cout << "[MatchmakingServer] 予約を断られました sid=" << rr.sessionID
                                << " 番号=" << e.id << " 理由=" << (int)rr.reason << "\n";
                            pl->tried.push_back(e.id);
                            pl->serverId = 0;
                            break;
                        }

                        // 予約が通った。全員に、このゲームサーバーの住所を渡す
                        e.acceptedSinceLoad++;
                        for (int s = 0; s < pl->seats; ++s)
                        {
                            if (!PeerAlive(pl->peers[s], pl->peerIds[s])) continue;   // 入らなければゲームサーバーが15秒で取り消す
                            MatchFoundPacket mf{};
                            mf.sessionID = pl->sessionID;
                            mf.token = pl->tokens[s];
                            mf.slot = (uint8_t)s;
                            mf.gameHost = e.publicHost;   // 0 = ロビーと同じ住所
                            mf.gamePort = e.gamePort;
                            enet_peer_send(pl->peers[s], 0,
                                enet_packet_create(&mf, sizeof(mf), ENET_PACKET_FLAG_RELIABLE));
                        }
                        enet_host_flush(server);
                        ++statMatches;
                        std::cout << "[MatchmakingServer] MatchFound 送信 sessionID=" << pl->sessionID
                            << " → 番号=" << e.id << " ポート=" << e.gamePort
                            << " (" << (int)((now - pl->firstMs) + 0.5) << "ms)\n";

                        for (int s = 0; s < pl->seats; ++s)
                        {
                            ENetPeer* pp = pl->peers[s];
                            waitingClients.erase(
                                std::remove_if(waitingClients.begin(), waitingClients.end(),
                                    [&](const ClientInfo& c) { return c.peer == pp; }),
                                waitingClients.end());
                        }
                        pl->done = true;
                        break;
                    }
                    case SvcType::SessionClosed:
                    {
                        if (size < sizeof(SvcSessionClosed)) break;
                        SvcSessionClosed sc{}; std::memcpy(&sc, body, sizeof(sc));
                        // すぐ空きに戻す（正しい数は次の Load で上書きされる）
                        if (sc.how == CLOSED_FINISHED && e.sessions > 0) e.sessions--;
                        if (sc.how == CLOSED_EXPIRED && e.pending > 0) e.pending--;
                        break;
                    }
                    default:
                        break;   // Ping など
                    }
                });

            // 3秒何も届かない・切れた → 登録簿から外す
            if (!e.link->IsOpen() || now - e.link->LastRecvMs() > LINK_TIMEOUT_MS)
            {
                if (e.registered)
                    std::cout << "[MatchmakingServer] ゲームサーバーが外れました 番号=" << e.id
                    << " ポート=" << e.gamePort << "\n";
                e.link->Close();
                e.dead = true;
                continue;
            }
            // 生きている知らせ（ゲームサーバー側も3秒で切れたとみなす）
            if (now - e.lastPingMs >= LINK_HEARTBEAT_MS)
            {
                e.lastPingMs = now;
                e.link->Send((uint8_t)SvcType::Ping, nullptr, 0, now);
            }
        }

        // 外れたゲームサーバーに返事待ちの予約があれば、別のゲームサーバーで予約し直す
        for (auto& e : servers)
        {
            if (!e.dead) continue;
            for (auto& p : placements)
                if (!p.done && p.serverId == e.id) { p.tried.push_back(e.id); p.serverId = 0; }
        }
        servers.erase(std::remove_if(servers.begin(), servers.end(),
            [](const GameServerEntry& e) { return e.dead; }), servers.end());

        // ===== 組み合わせを作る =====
        // 切断済み・切断中のピアを掴んだまま MatchFound を送っても届かない。
        // ENetPeer はホストの配列から再利用されるので、待機列に残った
        // ポインタが死んだ接続を指していることがある
        waitingClients.erase(
            std::remove_if(waitingClients.begin(), waitingClients.end(),
                [](const ClientInfo& c) {
                    return !c.peer || c.peer->state != ENET_PEER_STATE_CONNECTED;
                }),
            waitingClients.end());

        if (!maintenance)
        {
            std::vector<ClientInfo*> readyList;
            for (auto& c : waitingClients)
                if (c.ready && !c.placing && c.mode == GameMode::Duel) readyList.push_back(&c);

            const int seats = RuleOf(GameMode::Duel).players;
            for (size_t i = 0; i + seats <= readyList.size(); i += seats)
            {
                Placement p;
                p.sessionID = NextSessionID();
                p.mode = GameMode::Duel;
                p.seats = seats;
                p.firstMs = now;
                p.triedResetMs = now;
                for (int s = 0; s < seats; ++s)
                {
                    p.peers[s] = readyList[i + s]->peer;
                    p.peerIds[s] = readyList[i + s]->peer->connectID;
                    p.tokens[s] = MakeToken();
                    readyList[i + s]->placing = true;
                }
                placements.push_back(p);
            }
        }

        // ===== 置き場所を決める（予約は送りっぱなしで、返事は上の Poll で受ける） =====
        for (auto& p : placements)
        {
            if (p.done) continue;

            // 誰かが抜けた。残りを待ち行列へ戻す。送ってある予約はゲームサーバーで期限切れになる
            bool lost = false;
            for (int s = 0; s < p.seats; ++s)
                if (!PeerAlive(p.peers[s], p.peerIds[s])) lost = true;
            if (lost)
            {
                for (int s = 0; s < p.seats; ++s)
                    for (auto& c : waitingClients)
                        if (c.peer == p.peers[s]) c.placing = false;
                p.done = true;
                continue;
            }

            // 返事が来ない。別のゲームサーバーで予約し直す
            if (p.serverId != 0 && now - p.sentMs > RESERVE_TIMEOUT_MS)
            {
                std::cout << "[MatchmakingServer] 予約の返事がありません sid=" << p.sessionID
                    << " 番号=" << p.serverId << "\n";
                p.tried.push_back(p.serverId);
                p.serverId = 0;
            }
            if (p.serverId != 0) continue;   // 返事待ち

            if (now - p.triedResetMs >= RETRY_TRIED_MS) { p.tried.clear(); p.triedResetMs = now; }

            if (GameServerEntry* g = PickServer(p))
            {
                SvcReserve r{};
                r.sessionID = p.sessionID;
                r.mode = p.mode;
                for (int s = 0; s < p.seats; ++s) r.tokens[s] = p.tokens[s];
                g->link->SendMsg((uint8_t)SvcType::Reserve, r, now);
                p.serverId = g->id;
                p.sentMs = now;
                continue;
            }

            // 置き場所が無い。10秒は「探しています」のまま待ち、それでも無ければ断る
            if (now - p.firstMs >= PLACE_GIVEUP_MS)
            {
                for (int s = 0; s < p.seats; ++s)
                    if (PeerAlive(p.peers[s], p.peerIds[s])) Reject(p.peers[s], REJECT_NO_SERVER);
                ++statFailed;
                std::cout << "[MatchmakingServer] 置き場所がありません。断りました sid=" << p.sessionID << "\n";
                for (int s = 0; s < p.seats; ++s)
                    for (auto& c : waitingClients)
                        if (c.peer == p.peers[s]) { c.placing = false; c.ready = false; }
                p.done = true;
            }
        }
        placements.erase(std::remove_if(placements.begin(), placements.end(),
            [](const Placement& p) { return p.done; }), placements.end());

        // ===== 1秒ごとの集計 =====
        ++statLoops;
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;
            int ready = 0;
            for (auto& c : waitingClients) if (c.ready && !c.placing) ++ready;

            // ゲームサーバーごとの「ポート:試合数/定員」。どこに置かれたかが見える
            std::string list;
            for (const auto& e : servers)
            {
                if (!e.registered) continue;
                list += " " + std::to_string(e.gamePort) + ":" + std::to_string(Busy(e))
                    + "/" + std::to_string(e.capacity);
            }
            if (list.empty()) list = " なし";

            printf("[MMSTAT] queue=%zu ready=%d placing=%zu matches/s=%.1f failed/s=%.1f "
                "loopHz=%.1f maint=%d servers:%s\n",
                waitingClients.size(), ready, placements.size(),
                statMatches / sec, statFailed / sec,
                statLoops / sec, maintenance ? 1 : 0, list.c_str());
            fflush(stdout);

            statLast = clk::now();
            statLoops = 0; statMatches = 0; statFailed = 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}
