/**
 * @file LoadTestClient.cpp
 * @brief サーバー負荷試験用のヘッドレスクライアント。
 *        1プロセスで N 人分の仮想プレイヤーを動かし、
 *        マッチングのみ（--mode=match）または対戦まで（--mode=game）を再現する。
 *
 * 使い方:
 *   ./LoadTestClient --host=35.75.139.198 --count=50 --mode=match
 *   ./LoadTestClient --host=35.75.139.198 --count=20 --mode=game --duration=30
 *
 * オプション:
 *   --host=IP           接続先（既定 127.0.0.1）
 *   --count=N           仮想クライアント数（既定 10）
 *   --mode=match|game   match=マッチング成立まで / game=対戦まで（既定 match）
 *   --rate=R            投入レート(人/秒)。0 なら全員同時投入（既定 0）
 *   --duration=S        試験の上限時間(秒)（既定 30）
 *   --game-mode=duel|team|ffa  並ぶモード（既定 duel）。2対2と4人戦はサーバーが開けている間だけ
 *   --fight             全員がデモの相手と同じ動き（いちばん近い敵を狙って撃つ）。ルールの試験用。
 *                       --mode=game を兼ねる。遮蔽の無いマップ（GameServer --allow-dev --map=0）と組む
 */
#include <enet/enet.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>

#include "Net/MatchPackets.h"
#include "Net/Packets.h"
#include "Sim/MoveSim.h"   // BTN_SHOOT などの入力ビット定義

static constexpr uint16_t MATCH_PORT = 7778;
static constexpr double   TICK_MS = 1000.0 / 60.0;

/// Demo opponent tuning. Both values make the bot weaker as they grow.
/// Start weak: a visitor who never lands a hit will just walk away.
static constexpr double   BOT_AIM_ERROR = 0.10;   ///< aim scatter, radians
static constexpr uint32_t BOT_STRAFE_TICKS = 40;     ///< ticks between direction flips
static constexpr uint32_t BOT_FIRE_TICKS = 24;     ///< ticks between shots
static constexpr double   DEMO_REQUEUE_MS = 2000.0; ///< pause before queueing again

using clk = std::chrono::steady_clock;
static clk::time_point g_t0;

/// @brief 試験開始からの経過ミリ秒。
static double NowMs()
{
    return std::chrono::duration<double, std::milli>(clk::now() - g_t0).count();
}

enum class Mode { Match, Game };

/// @brief 仮想プレイヤーの進行状態。
enum class St { Idle, MMConnecting, Queued, Matched, GameConnecting, InGame, Failed };

/// @brief 仮想プレイヤー1人分。実クライアントの通信手順だけを再現する。
struct Bot
{
    int       id = 0;
    St        state = St::Idle;
    ENetPeer* mmPeer = nullptr;
    ENetPeer* gamePeer = nullptr;
    double    tSpawn = 0.0;   ///< enet_host_connect を発行した時刻
    double    tJoin = 0.0;    ///< JoinQueue 送信時刻
    double    tMatch = 0.0;   ///< MatchFound 受信時刻
    double    tInGame = 0.0;  ///< GameServer 接続完了時刻
    uint32_t  tick = 0;
    uint32_t  gsRecv = 0;     ///< 受信した GameState 数
    uint8_t   histBtn[3]{};
    uint16_t  histYaw[3]{};
    uint16_t  histPitch[3]{};
    uint32_t  rng = 1;        ///< 入力生成用の xorshift 状態
    uint64_t sessionID = 0;   ///< MatchFound で受け取ったセッション（64bit）
    uint64_t token = 0;       ///< 同スロットの鍵
    ENetAddress gameAddr{};   ///< MatchFound で受け取ったゲームサーバーの住所
    uint8_t  slot = 0;          ///< 自分の席。GameStart で確定する
    GameMode matchMode = GameMode::Duel;   ///< 入った試合のモード。GameStart で確定する（チーム分けに使う）
    float    myX = 0, myZ = 0;
    float    oppX = 0, oppZ = 0;     ///< 狙う相手（生きている敵のうち、いちばん近い人）
    bool     hasTarget = false;      ///< 狙える敵がいる（敵が全員倒れているなら false）
    int      myAmmo = 30;       ///< auth から読む自分の残弾
    bool     haveState = false;
    uint32_t fireCooldown = 0;
    uint32_t strafeTimer = 0;
    int      strafeDir = 1;
    double   requeueAtMs = 0.0; ///< demo: 並び直す時刻。0 は予定なし
};

/// @brief 昇順ソート済み配列からパーセンタイルを取る。
static double Pct(const std::vector<double>& v, double p)
{
    if (v.empty()) return 0.0;
    size_t i = (size_t)(p * (v.size() - 1));
    return v[i];
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::string host = "127.0.0.1";
    int    count = 10;
    Mode   mode = Mode::Match;
    bool strafe = false;    ///< ラグ補償の計測用。左右へ全力往復し射撃しない
    bool demo = false;      ///< exhibition opponent: one bot that queues for ever
    bool fight = false;     ///< 全員がデモの相手と同じ動きをする（ルールの試験用）
    double rate = 0.0;
    double duration = 30.0;
    double joinDelayMs = 0.0;   ///< test only: wait this long after MatchFound before joining the GameServer
    GameMode gameMode = GameMode::Duel;   ///< 並ぶモード

    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a.rfind("--host=", 0) == 0)          host = a.substr(7);
        else if (a == "--strafe")                strafe = true;
        else if (a == "--demo")                  demo = true;
        else if (a == "--fight")                 fight = true;
        else if (a.rfind("--count=", 0) == 0)    count = atoi(a.c_str() + 8);
        else if (a.rfind("--mode=", 0) == 0)     mode = (a.substr(7) == "game") ? Mode::Game : Mode::Match;
        else if (a.rfind("--rate=", 0) == 0)     rate = atof(a.c_str() + 7);
        else if (a.rfind("--duration=", 0) == 0) duration = atof(a.c_str() + 11);
        else if (a.rfind("--join-delay-ms=", 0) == 0) joinDelayMs = atof(a.c_str() + 16);
        else if (a.rfind("--game-mode=", 0) == 0)
        {
            std::string m = a.substr(12);
            gameMode = (m == "team") ? GameMode::Team : (m == "ffa") ? GameMode::FreeForAll : GameMode::Duel;
        }
    }

    // The exhibition opponent is a single bot that never stops, so the other
    // switches are forced rather than trusted to the command line.
    if (demo) { mode = Mode::Game; count = 1; duration = 1e9; }
    if (fight) mode = Mode::Game;

    if (enet_initialize() != 0) { printf("enet_initialize failed\n"); return 1; }
    g_t0 = clk::now();

    // ゲームサーバーの住所は MatchFound で受け取る（Bot::gameAddr）
    ENetAddress mmAddr{};
    enet_address_set_host(&mmAddr, host.c_str());   mmAddr.port = MATCH_PORT;

    // マッチング用と対戦用でホストを分ける（実クライアントと同じ構成）
    ENetHost* mmHost = enet_host_create(nullptr, count + 2, 1, 0, 0);
    ENetHost* gameHost = enet_host_create(nullptr, count + 2, 1, 0, 0);
    if (!mmHost || !gameHost) { printf("enet_host_create failed\n"); return 1; }

    // 実体は最初に確保し、以後リサイズしない（peer->data のポインタを安定させるため）
    std::vector<Bot> bots(count);
    for (int i = 0; i < count; ++i) { bots[i].id = i; bots[i].rng = 12345u + i * 2654435761u; }

    static const char* GAME_MODE_NAMES[] = { "duel", "team", "ffa" };
    printf("[LOAD] host=%s count=%d mode=%s game-mode=%s rate=%.1f duration=%.0fs%s\n",
        host.c_str(), count, (mode == Mode::Match ? "match" : "game"),
        GAME_MODE_NAMES[(int)gameMode], rate, duration, fight ? " fight" : "");
    fflush(stdout);
    if (joinDelayMs > 0.0) { printf("[DEMO] join delay %.0fms (test)\n", joinDelayMs); fflush(stdout); }

    int    spawned = 0;
    double lastMs = NowMs();
    double inputAccum = 0.0;
    double reportAccum = 0.0;
    double burstDoneMs = -1.0;

    while (NowMs() < duration * 1000.0)
    {
        double now = NowMs();
        double dt = now - lastMs;
        lastMs = now;

        // --- 投入 ---
        int want = (rate <= 0.0) ? count : (int)(now / 1000.0 * rate) + 1;
        if (want > count) want = count;
        while (spawned < want)
        {
            Bot& b = bots[spawned];
            b.tSpawn = NowMs();
            b.mmPeer = enet_host_connect(mmHost, &mmAddr, 1, 0);
            if (b.mmPeer) { b.mmPeer->data = &b; b.state = St::MMConnecting; }
            else { b.state = St::Failed; }
            ++spawned;
        }

        // --- マッチングサーバーとの通信 ---
        ENetEvent ev{};
        while (enet_host_service(mmHost, &ev, 0) > 0)
        {
            Bot* b = ev.peer ? (Bot*)ev.peer->data : nullptr;
            if (ev.type == ENET_EVENT_TYPE_CONNECT && b)
            {
                JoinQueuePacket pkt{};   // 版は初期値のまま
                pkt.mode = gameMode;
                enet_peer_send(b->mmPeer, 0,
                    enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE));
                b->state = St::Queued;
                b->tJoin = NowMs();
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                const size_t n = ev.packet->dataLength;
                MatchPacketType t{};
                if (n >= 1) std::memcpy(&t, ev.packet->data, sizeof(t));

                if (b && t == MatchPacketType::MatchFound && b->state == St::Queued)
                {
                    // 入口のパケットは後ろに足すだけなので、知っている長さ以上なら読む
                    MatchFoundPacket mf{};
                    if (n >= sizeof(mf)) std::memcpy(&mf, ev.packet->data, sizeof(mf));
                    if (n < sizeof(mf) || mf.version != PROTOCOL_VERSION)
                    {
                        // 古いサーバー（EC2 への入れ忘れ）。繋がずに止める
                        printf("[DEMO] MatchFound の版が違う (%zuB, v%u)\n", n, (unsigned)mf.version);
                        fflush(stdout);
                        b->state = St::Failed;
                    }
                    else
                    {
                        b->tMatch = NowMs();
                        b->state = St::Matched;
                        b->sessionID = mf.sessionID;
                        b->token = mf.token;
                        // 0 ならロビーと同じ住所
                        b->gameAddr.host = mf.gameHost ? mf.gameHost : mmAddr.host;
                        b->gameAddr.port = mf.gamePort;
                        printf("[DEMO] MatchFound sid=%llu port=%u\n",
                            (unsigned long long)mf.sessionID, (unsigned)mf.gamePort);
                        fflush(stdout);
                    }
                }
                else if (b && t == MatchPacketType::Rejected && n >= sizeof(RejectedPacket))
                {
                    RejectedPacket rj{};
                    std::memcpy(&rj, ev.packet->data, sizeof(rj));
                    printf("[DEMO] rejected: reason=%u server accepts v%u-v%u (we are v%u)\n",
                        (unsigned)rj.reason, (unsigned)rj.minVersion, (unsigned)rj.maxVersion,
                        (unsigned)PROTOCOL_VERSION);
                    fflush(stdout);
                    b->state = St::Failed;
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT && b)
            {
                // Ignore the notice for a peer we have already replaced. Without
                // this, the late disconnect of the old peer kills the attempt we
                // just started when queueing again.
                if (ev.peer != b->mmPeer) { /* stale peer */ }
                else if (b->state == St::MMConnecting || b->state == St::Queued)
                    b->state = St::Failed;
            }
        }

        // --- Matched の後処理（モードで分岐）---
        for (auto& b : bots)
        {
            if (b.state != St::Matched) continue;
            // Test only: stay away from the GameServer for a while after the
            // match is made, as a frozen or crashed opponent would.
            if (joinDelayMs > 0.0 && NowMs() - b.tMatch < joinDelayMs) continue;
            if (mode == Mode::Match)
            {
                // マッチング単体の試験なのでここで離脱
                if (b.mmPeer) { enet_peer_disconnect(b.mmPeer, 0); b.mmPeer = nullptr; }
                b.state = St::InGame;   // 完了扱い（集計を簡単にするため使い回す）
            }
            else
            {
                if (b.mmPeer) { enet_peer_disconnect(b.mmPeer, 0); b.mmPeer = nullptr; }
                b.gamePeer = enet_host_connect(gameHost, &b.gameAddr, 1, 0);
                if (b.gamePeer) { b.gamePeer->data = &b; b.state = St::GameConnecting; }
                else
                {
                    printf("[DEMO] game connect failed (no free peer slot)\n");
                    fflush(stdout);
                    b.state = St::Failed;
                }
            }
        }

        // --- ゲームサーバーとの通信 ---
        while (enet_host_service(gameHost, &ev, 0) > 0)
        {
            Bot* b = ev.peer ? (Bot*)ev.peer->data : nullptr;
            if (ev.type == ENET_EVENT_TYPE_CONNECT && b)
            {
                b->state = St::InGame;
                b->tInGame = NowMs();

                // 接続したら即座に名乗る。これが無いとスロットが埋まらない
                JoinSessionPacket jp{};
                jp.sessionID = b->sessionID;
                jp.token = b->token;
                enet_peer_send(b->gamePeer, 0,
                    enet_packet_create(&jp, sizeof(jp), ENET_PACKET_FLAG_RELIABLE));
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                if (b && ev.packet->dataLength >= sizeof(PacketType))
                {
                    PacketType pt{};
                    std::memcpy(&pt, ev.packet->data, sizeof(pt));

                    if (pt == PacketType::GameStart
                        && ev.packet->dataLength >= sizeof(GameStartPacket))
                    {
                        GameStartPacket gp{};
                        std::memcpy(&gp, ev.packet->data, sizeof(gp));
                        b->slot = gp.playerID;
                        b->matchMode = gp.mode;
                    }
                    else if (pt == PacketType::GameState
                        && ev.packet->dataLength >= GAME_STATE_HEADER_SIZE)
                    {
                        // 人数分だけ届く。人数が上限以下で、長さがぴったりのときだけ使う
                        const size_t n = ev.packet->dataLength;
                        GameStatePacket gs{};
                        std::memcpy(&gs, ev.packet->data, n < sizeof(gs) ? n : sizeof(gs));
                        if (gs.playerCount <= MAX_PLAYERS && n == GameStateWireSize(gs.playerCount)
                            && b->slot < gs.playerCount)
                        {
                            b->myX = gs.players[b->slot].x; b->myZ = gs.players[b->slot].z;

                            // 狙うのは、生きている敵のうちいちばん近い人。自分と味方（同じチーム）は狙わない
                            const uint8_t myTeam = TeamOf(b->matchMode, b->slot);
                            float best = 1e30f;
                            b->hasTarget = false;
                            for (uint8_t i = 0; i < gs.playerCount; ++i)
                            {
                                if (TeamOf(b->matchMode, i) == myTeam || gs.players[i].hp == 0) continue;
                                float dx = gs.players[i].x - b->myX, dz = gs.players[i].z - b->myZ;
                                float d2 = dx * dx + dz * dz;
                                if (d2 < best)
                                {
                                    best = d2;
                                    b->oppX = gs.players[i].x; b->oppZ = gs.players[i].z;
                                    b->hasTarget = true;
                                }
                            }
                            b->myAmmo = gs.auth.wAmmo;   // auth is our own weapon state
                            b->haveState = true;
                            ++b->gsRecv;
                        }
                    }
                    else if (pt == PacketType::GameEnd)
                    {
                        b->state = St::Failed;   // demo: the cue to queue again
                    }
                }
                enet_packet_destroy(ev.packet);
            }
            else if (ev.type == ENET_EVENT_TYPE_DISCONNECT && b)
            {
                if (ev.peer == b->gamePeer) b->state = St::Failed;
            }
        }

        // --- demo: queue again once the match is over, so the next visitor
        //     always has an opponent waiting ---
        if (demo && bots[0].state == St::Failed)
        {
            Bot& b = bots[0];
            if (b.gamePeer) { enet_peer_disconnect_now(b.gamePeer, 0); b.gamePeer = nullptr; }
            if (b.mmPeer) { enet_peer_disconnect_now(b.mmPeer, 0);   b.mmPeer = nullptr; }

            if (b.requeueAtMs == 0.0)
            {
                // Queueing straight away races the server tearing the old
                // session down, and it also gives the visitor time to read the
                // result screen.
                b.requeueAtMs = now + DEMO_REQUEUE_MS;
            }
            else if (now >= b.requeueAtMs)
            {
                b.tick = 0; b.gsRecv = 0; b.slot = 0;
                b.matchMode = GameMode::Duel; b.hasTarget = false;
                b.myAmmo = 30; b.haveState = false;
                b.fireCooldown = 0; b.strafeTimer = 0; b.strafeDir = 1;
                b.sessionID = 0; b.token = 0;
                for (int k = 0; k < 3; ++k)
                {
                    b.histBtn[k] = 0; b.histYaw[k] = 0; b.histPitch[k] = 0;
                }
                b.requeueAtMs = 0.0;

                b.tSpawn = now;
                b.mmPeer = enet_host_connect(mmHost, &mmAddr, 1, 0);
                if (b.mmPeer) { b.mmPeer->data = &b; b.state = St::MMConnecting; }
            }
        }

        // --- 60Hz で PlayerInput を送る（対戦モードのみ）---
        if (mode == Mode::Game)
        {
            inputAccum += dt;
            // The console blocks the whole process while its window is in
            // selection mode, and the scheduler can stall us too. Without this
            // the bot dumps every missed tick at once, which the server cannot
            // drain because catch-up is capped. Same clamp the client has.
            if (inputAccum > 250.0) inputAccum = 250.0;
            while (inputAccum >= TICK_MS)
            {
                inputAccum -= TICK_MS;
                for (auto& b : bots)
                {
                    if (b.state != St::InGame || !b.gamePeer) continue;

                    // xorshift で適当に動き回る入力を作る
                    b.rng ^= b.rng << 13; b.rng ^= b.rng >> 17; b.rng ^= b.rng << 5;
                    uint8_t  buttons;
                    uint16_t yaw;
                    if (strafe)
                    {
                        // ラグ補償の計測用：0.5秒ごとに左右へ全力ストレイフし、向きは固定。
                        // ランダム移動だと移動量が安定せず、乱数ヨーの射撃がログを汚すため撃たせない。
                        buttons = ((b.tick / 30) & 1) ? BTN_LEFT : BTN_RIGHT;
                        yaw = 0;
                    }
                    else if (demo || fight)
                    {
                        buttons = 0;
                        yaw = b.histYaw[0];

                        // 自分が倒れていても撃つのはやめない（倒れた人の弾をサーバーが捨てるかの確認を兼ねる）。
                        // 狙える敵がいなければ止まって待つ
                        if (b.haveState && b.hasTarget)
                        {
                            float dx = b.oppX - b.myX, dz = b.oppZ - b.myZ;
                            float dist = std::sqrt(dx * dx + dz * dz);

                            // Face the opponent. Angle16: 0 is +Z, 16384 is +X.
                            double aim = std::atan2((double)dx, (double)dz);

                            // Miss on purpose. Perfect aim makes the match pointless.
                            b.rng ^= b.rng << 13; b.rng ^= b.rng >> 17; b.rng ^= b.rng << 5;
                            double err = ((double)(b.rng & 0xFFFF) / 65536.0 - 0.5) * BOT_AIM_ERROR;
                            yaw = (uint16_t)(int32_t)llround(
                                (aim + err) * (65536.0 / 6.283185307179586));

                            // Keep a distance: close in when far, back off when near.
                            if (dist > 14.0f)     buttons |= BTN_FWD;
                            else if (dist < 6.0f) buttons |= BTN_BACK;

                            // Keep moving sideways. Standing still is just a target.
                            if (++b.strafeTimer >= BOT_STRAFE_TICKS)
                            {
                                b.strafeTimer = 0; b.strafeDir = -b.strafeDir;
                            }
                            buttons |= (b.strafeDir > 0) ? BTN_RIGHT : BTN_LEFT;

                            // Reload when dry. The press is edge triggered, so
                            // holding it down is harmless.
                            if (b.myAmmo <= 0)
                            {
                                buttons |= BTN_RELOAD;
                            }
                            else if (b.fireCooldown > 0) --b.fireCooldown;
                            else if (dist < 25.0f)
                            {
                                buttons |= BTN_SHOOT; b.fireCooldown = BOT_FIRE_TICKS;
                            }
                        }
                    }
                    else
                    {
                        buttons = (uint8_t)(b.rng & 0x0F);                    // 移動4方向
                        if ((b.rng & 0x300) == 0x300) buttons |= BTN_SHOOT;   // たまに射撃
                        yaw = (uint16_t)(b.rng >> 16);
                    }

                    ++b.tick;
                    b.histBtn[2] = b.histBtn[1]; b.histBtn[1] = b.histBtn[0]; b.histBtn[0] = buttons;
                    b.histYaw[2] = b.histYaw[1]; b.histYaw[1] = b.histYaw[0];
                    b.histYaw[0] = yaw;
                    b.histPitch[2] = b.histPitch[1]; b.histPitch[1] = b.histPitch[0];
                    b.histPitch[0] = 0;

                    PlayerInputPacket p{};
                    p.tick = b.tick;
                    p.bufferTicks = 2;
                    for (int k = 0; k < 3; ++k)
                    {
                        p.buttons[k] = b.histBtn[k];
                        p.yaw[k] = b.histYaw[k];
                        p.pitch[k] = b.histPitch[k];
                    }
                    enet_peer_send(b.gamePeer, 0,
                        enet_packet_create(&p, sizeof(p), ENET_PACKET_FLAG_UNSEQUENCED));
                }
            }
        }

        // --- 進行状況の集計（毎ループ。バースト完了を正確に取るため）---
        int nQueued = 0, nMatched = 0, nFailed = 0;
        for (auto& b : bots)
        {
            if (b.state == St::Queued) ++nQueued;
            else if (b.state == St::Matched || b.state == St::GameConnecting || b.state == St::InGame) ++nMatched;
            else if (b.state == St::Failed) ++nFailed;
        }
        if (burstDoneMs < 0.0 && nMatched >= count) burstDoneMs = NowMs();
        if (mode == Mode::Match && nMatched + nFailed >= count) break;

        // --- 1秒ごとの進捗 ---
        reportAccum += dt;
        reportAccum += dt;
        if (reportAccum >= 1000.0)
        {
            reportAccum = 0.0;
            printf("[LOAD] t=%.1fs spawned=%d queued=%d matched=%d failed=%d\n",
                NowMs() / 1000.0, spawned, nQueued, nMatched, nFailed);
            fflush(stdout);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // --- 集計 ---
    std::vector<double> waits;
    int matched = 0, failed = 0;
    uint64_t gsTotal = 0;
    for (auto& b : bots)
    {
        if (b.tMatch > 0.0) { waits.push_back(b.tMatch - b.tJoin); ++matched; }
        if (b.state == St::Failed) ++failed;
        gsTotal += b.gsRecv;
    }
    std::sort(waits.begin(), waits.end());

    // 接続確立にかかった時間（enet_host_connect 発行 → CONNECT イベント）
    std::vector<double> conns;
    for (auto& b : bots)
        if (b.tJoin > 0.0) conns.push_back(b.tJoin - b.tSpawn);
    std::sort(conns.begin(), conns.end());

    printf("\n===== RESULT =====\n");
    printf("mode=%s count=%d\n", (mode == Mode::Match ? "match" : "game"), count);
    printf("matched : %d / %d (%.1f%%)  failed=%d\n",
        matched, count, count ? 100.0 * matched / count : 0.0, failed);
    if (!waits.empty())
        printf("queue wait ms : p50=%.1f p95=%.1f max=%.1f\n",
            Pct(waits, 0.50), Pct(waits, 0.95), waits.back());
    if (!conns.empty())
        printf("connect ms    : p50=%.1f p95=%.1f max=%.1f\n",
            Pct(conns, 0.50), Pct(conns, 0.95), conns.back());
    if (burstDoneMs > 0.0)
        printf("burst complete: %.1f ms (投入開始から全員マッチまで)\n", burstDoneMs);
    if (mode == Mode::Game)
    {
        // 1人あたりの GameState 受信レート。サーバーが60Hz配信を保てているかの直接指標
        double endMs = NowMs();
        std::vector<double> rates;
        for (auto& b : bots)
        {
            if (b.tInGame <= 0.0) continue;
            double sec = (endMs - b.tInGame) / 1000.0;
            if (sec > 1.0) rates.push_back(b.gsRecv / sec);
        }
        std::sort(rates.begin(), rates.end());
        printf("in-game bots  : %zu\n", rates.size());
        if (!rates.empty())
            printf("GameState/s   : min=%.1f p50=%.1f max=%.1f  (期待値 60)\n",
                rates.front(), Pct(rates, 0.50), rates.back());
    }
    fflush(stdout);

    enet_host_destroy(mmHost);
    enet_host_destroy(gameHost);
    enet_deinitialize();
    return 0;
}