/**
  * @file GameServer.cpp
  * @brief ゲームサーバーのエントリーポイント。Linux 対応版。
  */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#define close(s)    closesocket(s)
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include<cstdio>
#include "GameSession.h"
#include "Sim/DeterminismTest.h"
#include "Net/MatchPackets.h"   // SessionStart / SessionReady（マッチングサーバーと共通の定義）
#include <mutex>

  /// @brief クライアント向け ENet リスンポート
static constexpr uint16_t GAME_PORT = 7777;

/// @brief MatchmakingServer との内部 TCP 通信ポート
static constexpr uint16_t INTERNAL_TCP_PORT = 7780;

/// @brief 同時接続できるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 400;

/**
 * @struct PendingSession
 * @brief MatchmakingServer から予約されたが、まだ両者が揃っていないセッション。
 *        先着順ペアリングを廃し、トークンでスロットを決める。
 */
struct PendingSession
{
    uint64_t  sessionID = 0;                  ///< 64bit。マッチングを再起動しても前の試合と重ならない
    GameMode  mode = GameMode::Duel;          ///< 席の数はモードで決まる
    uint64_t  token[MAX_PLAYERS] = {};        ///< 各スロットの鍵
    ENetPeer* peer[MAX_PLAYERS] = {};         ///< 埋まったピア
    GameSession* session = nullptr;           ///< 全席がそろったら生成
    double    createdMs = 0.0;                ///< 期限切れ判定用
};

/// @brief 予約から両者が揃うまでの猶予。過ぎたら入室済みの側へ取り消しを伝えて破棄する。
///        普段の入室は1〜2秒（クライアントのモデル読み込み）。クライアントはこれより長く
///        （20秒）待つので、通常はサーバーが先に決めて伝える
static constexpr double PENDING_TIMEOUT_MS = 15000.0;


/// @brief MatchmakingServer から通知された予約済みスロット数
static std::atomic<int> g_pendingSlots{ 0 };

static std::vector<PendingSession> g_pending;
static std::mutex                  g_pendingMutex;

int GameSession::graceTicksSetting = 2700;   ///< 45秒
bool GameSession::allowDevPackets = false;   ///< --allow-devで有効

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/**
 * @brief MatchmakingServer からの TCP 接続を受け付けるスレッド関数。
 */
void TcpListenerThread()
{
#ifdef _WIN32
    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET)
#else
    int listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock < 0)
#endif
    {
        std::cerr << "[GameServer] TCP ソケット作成失敗\n";
        return;
    }

    int opt = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(INTERNAL_TCP_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) < 0)
    {
        std::cerr << "[GameServer] TCP bind 失敗\n";
        close(listenSock);
        return;
    }

    listen(listenSock, 10);
    std::cout << "[GameServer] TCP リスナー起動 ポート: " << INTERNAL_TCP_PORT << "\n";

    while (true)
    {
#ifdef _WIN32
        SOCKET clientSock = accept(listenSock, nullptr, nullptr);
        if (clientSock == INVALID_SOCKET) continue;
#else
        int clientSock = accept(listenSock, nullptr, nullptr);
        if (clientSock < 0) continue;
#endif

        SessionStartPacket startPkt{};
        int received = recv(clientSock, (char*)&startPkt, sizeof(startPkt), 0);
        if (received != (int)sizeof(startPkt))
        {
            close(clientSock);
            continue;
        }

        std::cout << "[GameServer] SessionStart 受信 sessionID="
            << startPkt.sessionID << "\n";

        {
            std::lock_guard<std::mutex> lock(g_pendingMutex);
            PendingSession ps{};
            ps.sessionID = startPkt.sessionID;
            ps.mode = GameMode::Duel;   // SessionStart にモードが入るのは 1b から
            ps.token[0] = startPkt.token0;
            ps.token[1] = startPkt.token1;
            ps.createdMs = NowMs();
            g_pending.push_back(ps);
        }

        SessionReadyPacket readyPkt{};
        readyPkt.sessionID = startPkt.sessionID;
        readyPkt.accepted = 1;
        send(clientSock, (char*)&readyPkt, sizeof(readyPkt), 0);

        std::cout << "[GameServer] SessionReady 送信 sessionID="
            << startPkt.sessionID << "\n";

        close(clientSock);
    }

    close(listenSock);
}

/**
 * @brief 「この試合は始まらない」と伝えてから切る。
 *        理由を付けずに切ると、クライアントは途中の切断と区別できず、繋ぎ直しを繰り返す。
 *        disconnect_later なので、先に積んだこのパケットが届いてから切れる。
 */
static void CancelPeer(ENetPeer* peer, uint8_t reason)
{
    MatchCancelledPacket cp{};
    cp.reason = reason;
    enet_peer_send(peer, 0, enet_packet_create(&cp, sizeof(cp), ENET_PACKET_FLAG_RELIABLE));
    enet_peer_disconnect_later(peer, 0);
}

/**
 * @brief JoinSession を照合し、スロットへ割り当てる。
 *        2枠揃ったら GameSession を生成する。トークンが合わなければ切断。
 */
static void HandleJoinSession(ENetHost* host, ENetPeer* peer,
    const JoinSessionPacket& jp, std::vector<GameSession*>& sessions)
{
    std::lock_guard<std::mutex> lock(g_pendingMutex);

    for (auto& ps : g_pending)
    {
        if (ps.sessionID != jp.sessionID) continue;

        const int seats = RuleOf(ps.mode).players;
        for (int s = 0; s < seats; ++s)
        {
            if (ps.token[s] != jp.token) continue;

            // 同じピアからの再送。二重処理を避ける
            if (ps.peer[s] == peer) return;

            // 鍵を持っているのは本人だけなので、枠が埋まっていても差し替える。
            // Alt+F4 はプロセスが即死して ENet の切断通知が飛ばないため、
            // タイムアウト(8秒)より早く復帰すると、サーバーがまだ切断を
            // 認識していない状態で JoinSession が届く。
            if (ps.session && !ps.session->IsFinished())
            {
                ENetPeer* old = ps.peer[s];
                if (old && old != peer && old->state == ENET_PEER_STATE_CONNECTED)
                    enet_peer_disconnect_later(old, 0);

                ps.peer[s] = peer;
                ps.session->Reconnect(s, peer);
                std::cout << "[GameServer] Reconnect sid=" << jp.sessionID
                    << " slot=" << s << "\n";
                return;
            }

            // セッション生成前の入室。ここで埋まっているのは異常なので拒否する
            if (ps.peer[s])
            {
                std::cout << "[GameServer] JoinSession 拒否(枠使用中) sid="
                    << jp.sessionID << " slot=" << s << "\n";
                return;
            }

            ps.peer[s] = peer;
            std::cout << "[GameServer] JoinSession sid=" << jp.sessionID
                << " slot=" << s << "\n";

            bool full = true;
            for (int i = 0; i < seats; ++i)
                if (!ps.peer[i]) { full = false; break; }

            if (full && !ps.session)
            {
                ps.session = new GameSession(ps.mode, ps.peer);
                ps.session->Start();
                sessions.push_back(ps.session);
                std::cout << "[GameServer] セッション開始 sid=" << jp.sessionID << "\n";
            }
            return;
        }
    }

    // 知らないセッション、または鍵違い。居座らせない。
    // 理由を伝えるので、クライアントは繋ぎ直しを続けずにその場で止まる
    std::cout << "[GameServer] JoinSession 拒否 sid=" << jp.sessionID << "\n";
    CancelPeer(peer, CANCEL_UNKNOWN_SESSION);
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    // 検証用: 猶予の長さを変える。短縮すれば30秒待たずに済み、
    // 伸ばせばアプリ再起動からの復帰も試せる。
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a.rfind("--grace-ms=", 0) == 0)
        {
            int ms = std::atoi(a.c_str() + 11);
            if (ms > 0)
            {
                GameSession::graceTicksSetting = ms * 60 / 1000;
                std::cout << "[GameServer] grace override: " << ms << "ms\n";
            }
        }
        else if (a == "--allow-dev")
        {
            // 開発用パケット(MapSelect / NetSim)を開ける。本番では付けないこと。
            // クライアントの DEV_TOOLS はサーバーから判別できないので、
            // 運用者だけが開けられる鍵をサーバー側にも置く
            GameSession::allowDevPackets = true;
            std::cout << "[GameServer] dev packets enabled (MapSelect / NetSim)\n";
        }
    }

    if (enet_initialize() != 0)
    {
        std::cerr << "[GameServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    // Determinism self-check: must match the client's [DetTest] hash
    printf("[DetTest] hash=%08X\n", RunDeterminismTest());

    std::thread tcpThread(TcpListenerThread);
    tcpThread.detach();

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = GAME_PORT;

    ENetHost* server = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[GameServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }

    std::cout << "[GameServer] 起動完了 ポート: " << GAME_PORT << "\n";
    // 通信の版と、毎 tick の GameState の大きさ（資料の数字と突き合わせる）
    std::cout << "[GameServer] protocol v" << PROTOCOL_VERSION
        << " GameState 2人=" << GameStateWireSize(2) << "B "
        << MAX_PLAYERS << "人=" << GameStateWireSize(MAX_PLAYERS) << "B\n";

    std::vector<ENetPeer*>    waitingClients;
    std::vector<GameSession*> sessions;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto     statLast = clk::now();
    int      statLoops = 0;
    double   statWorkSum = 0.0, statWorkMax = 0.0;
    uint32_t lastSentPk = server->totalSentPackets;
    uint32_t lastRecvPk = server->totalReceivedPackets;
    uint32_t lastSentB = server->totalSentData;
    uint32_t lastRecvB = server->totalReceivedData;
    uint32_t lastStarve0 = 0, lastStarve1 = 0;
    uint32_t lastHold0 = 0, lastHold1 = 0;

    while (true)
    {
        auto loopBegin = clk::now();
        ENetEvent event{};
        while (enet_host_service(server, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[GameServer] クライアント接続\n";
                enet_peer_timeout(event.peer, 32, 8000, 20000);
                // ここではまだ何もしない。JoinSession を受け取ってから
                // トークンでスロットを決める（先着順ペアリングは廃止）
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // まだセッションに属していないピアからの JoinSession を先に処理する
                PacketType pt{};
                if (event.packet->dataLength >= sizeof(PacketType))
                    std::memcpy(&pt, event.packet->data, sizeof(pt));

                if (pt == PacketType::JoinSession)
                {
                    // 版番号は種類の直後。版が違うか長さが足りなければ古いクライアントなので、
                    // 理由を伝えて切る（審査版の JoinSession は 13B で、ここには
                    // セッション ID の下位が入っているので、版としては意味の無い値になる）
                    uint16_t ver = 0;
                    if (event.packet->dataLength >= 1 + sizeof(uint16_t))
                        std::memcpy(&ver, event.packet->data + 1, sizeof(ver));
                    if (ver != PROTOCOL_VERSION
                        || event.packet->dataLength < sizeof(JoinSessionPacket))
                    {
                        std::cout << "[GameServer] JoinSession 拒否(版 " << ver
                            << " / " << event.packet->dataLength << "B)\n";
                        CancelPeer(event.peer, CANCEL_VERSION);
                    }
                    else
                    {
                        JoinSessionPacket jp{};
                        std::memcpy(&jp, event.packet->data, sizeof(jp));
                        HandleJoinSession(server, event.peer, jp, sessions);
                    }
                    enet_packet_destroy(event.packet);
                    continue;
                }

                for (auto* session : sessions)
                {
                    if (session->HasPeer(event.peer))
                    {
                        session->OnReceive(event.peer, event.packet);
                        break;
                    }
                }
                enet_packet_destroy(event.packet);
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                std::cout << "[GameServer] クライアント切断\n";

                waitingClients.erase(
                    std::remove(waitingClients.begin(), waitingClients.end(), event.peer),
                    waitingClients.end());

                // 切断時点では ENet が既にピアを reset していて connectID が 0 なので、
                // ここだけはポインタで探す（HasPeer は connectID も見るので一致しない）。
                // 再利用された枠が古いセッションにも一致することがあるが、そちらは
                // dropped 済みで何もしない。break せず全セッションに渡す
                for (auto* session : sessions)
                    if (session->OwnsPeerPointer(event.peer))
                        session->OnDisconnect(event.peer);

                // 予約表からも外す。ENetPeer はホストの配列から再利用されるので、
                // 切断済みのポインタを残すと、同じ枠を割り当てられた次の接続が
                // 「同じピアからの再送」と誤判定され、無言で捨てられる
                {
                    std::lock_guard<std::mutex> lock(g_pendingMutex);
                    for (auto& ps : g_pending)
                        for (int s = 0; s < MAX_PLAYERS; ++s)
                            if (ps.peer[s] == event.peer) ps.peer[s] = nullptr;
                }
            }
        }

        for (auto* session : sessions)
            session->Update(server);

        // 終わったセッションの予約と、揃わないまま期限切れになった予約を捨てる。
        // sessions の delete より前に実行すること（ポインタが生きている間に判定する）
        {
            std::lock_guard<std::mutex> lock(g_pendingMutex);
            double now = NowMs();

            // 揃わないまま期限が切れた予約は、入室済みの側へ取り消しを伝えてから捨てる。
            // 以前は黙って捨てていたので、接続が生きたままのクライアントは
            // GameStart を永久に待っていた（相手のボットが止まった時など）
            for (auto& ps : g_pending)
            {
                if (ps.session || (now - ps.createdMs) <= PENDING_TIMEOUT_MS) continue;
                int joined = 0;
                for (int s = 0; s < MAX_PLAYERS; ++s)
                {
                    if (!ps.peer[s]) continue;
                    CancelPeer(ps.peer[s], CANCEL_NO_OPPONENT);
                    ps.peer[s] = nullptr;
                    ++joined;
                }
                std::cout << "[GameServer] 予約の期限切れ sid=" << ps.sessionID
                    << " joined=" << joined << "\n";
            }

            g_pending.erase(
                std::remove_if(g_pending.begin(), g_pending.end(),
                    [now](const PendingSession& ps) {
                        if (ps.session) return ps.session->IsFinished();
                        return (now - ps.createdMs) > PENDING_TIMEOUT_MS;
                    }),
                g_pending.end());
        }

        sessions.erase(
            std::remove_if(sessions.begin(), sessions.end(),
                [](GameSession* s) {
                    if (s->IsFinished()) { delete s; return true; }
                    return false;
                }),
            sessions.end());

        // このループでの実処理時間（スリープを除く）
        double workMs = std::chrono::duration<double, std::milli>(clk::now() - loopBegin).count();
        statWorkSum += workMs;
        if (workMs > statWorkMax) statWorkMax = workMs;
        ++statLoops;

        // 1秒ごとに集計を出力
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;

            uint32_t sentPk = server->totalSentPackets - lastSentPk;
            uint32_t recvPk = server->totalReceivedPackets - lastRecvPk;
            uint32_t sentB = server->totalSentData - lastSentB;
            uint32_t recvB = server->totalReceivedData - lastRecvB;
            uint32_t sv0 = 0, sv1 = 0, hv0 = 0, hv1 = 0;
            for (auto* s : sessions)
            {
                sv0 += s->GetStarveCount(0); sv1 += s->GetStarveCount(1);
                hv0 += s->GetHoldCount(0);   hv1 += s->GetHoldCount(1);
            }
            uint32_t q0 = 0, q1 = 0, debt0 = 0, debt1 = 0; int32_t lag0 = 0, lag1 = 0;
            for (auto* s : sessions)
            {
                q0 += s->GetQueueSize(0); q1 += s->GetQueueSize(1);
                lag0 = s->GetTickLag(0);  lag1 = s->GetTickLag(1);
                debt0 = s->GetHoldDebt(0); debt1 = s->GetHoldDebt(1);
            }
            // 決着したセッションが消えると合計が減るので、その場合は 0 扱いにする
            uint32_t starve0 = (sv0 >= lastStarve0) ? sv0 - lastStarve0 : 0;
            uint32_t starve1 = (sv1 >= lastStarve1) ? sv1 - lastStarve1 : 0;
            lastStarve0 = sv0; lastStarve1 = sv1;
            // 待った回数（step2）。starve は推測した回数
            uint32_t hold0 = (hv0 >= lastHold0) ? hv0 - lastHold0 : 0;
            uint32_t hold1 = (hv1 >= lastHold1) ? hv1 - lastHold1 : 0;
            lastHold0 = hv0; lastHold1 = hv1;

            printf("[STAT] sessions=%zu loopHz=%.1f work(avg/max)=%.2f/%.2fms "
                "in=%.0fpkt/s(%.1fKB/s) out=%.0fpkt/s(%.1fKB/s) "
                "starve=%u/%u tot=%u/%u hold=%u/%u debt=%u/%u q=%u/%u lag=%d/%d\n",
                sessions.size(),
                statLoops / sec,
                statLoops ? statWorkSum / statLoops : 0.0, statWorkMax,
                recvPk / sec, recvB / sec / 1024.0,
                sentPk / sec, sentB / sec / 1024.0,
                starve0, starve1, sv0, sv1, hold0, hold1, debt0, debt1, q0, q1, lag0, lag1);
            fflush(stdout);   // nohup 経由でも即ログに出す

            statLast = clk::now();
            statLoops = 0; statWorkSum = 0.0; statWorkMax = 0.0;
            lastSentPk = server->totalSentPackets;
            lastRecvPk = server->totalReceivedPackets;
            lastSentB = server->totalSentData;
            lastRecvB = server->totalReceivedData;
        }


        // 60Hz の予算から実処理時間を差し引いた分だけ眠る。
        // 固定16msだと実周期 = 16ms + 処理時間 になり、
        // 負荷が増えるほど GameState の配信レートが 60Hz を割る。
        constexpr double TICK_BUDGET_MS = 1000.0 / 60.0;
        double sleepMs = TICK_BUDGET_MS - workMs;
        if (sleepMs > 0.0)
            std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(sleepMs));
    }

    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}