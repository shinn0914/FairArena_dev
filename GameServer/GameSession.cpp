/**
 * @file GameSession.cpp
 * @brief GameSession の実装。入力受信・当たり判定・勝敗判定を行う。
 */
#include "GameSession.h"
#include "Net/Packets.h"
#include"Sim/Fixed.h"
#include"Sim/Hitbox.h"
#include <enet/enet.h>
#include <cstring>
#include <iostream>
#include<chrono>
#include<cmath>
#include<cstdlib>
#include<cstdio>


 /// @brief 胴体被弾時のダメージ量
static constexpr int BODY_DAMAGE = 10;

/// @brief 頭部被弾時のダメージ量
static constexpr int HEAD_DAMAGE = 30;

/// @brief 弾の最大飛距離
static constexpr float BULLET_MAX_DIST = Hitbox::SHOT_MAX_DIST;

// 下りの遅延キューは GameStatePacket の大きさの枠に入れて運ぶ
static_assert(sizeof(HitResultPacket) <= sizeof(GameStatePacket), "HitResultPacket must fit DelayedPacket");
static_assert(sizeof(RoundEndPacket) <= sizeof(GameStatePacket), "RoundEndPacket must fit DelayedPacket");

/// @brief サーバーの単調時計の現在時刻(ms)。ラグ補償の基準時刻。
static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/// @brief 席ごとの出現地点（x, z）。席0と1は今までの z=±15。
///        席2と3は仮の値で、モードごとの出現地点は step2 で決める
static const int SPAWN_XZ[MAX_PLAYERS][2] = { { 0, -15 }, { 0, 15 }, { -15, 0 }, { 15, 0 } };

GameSession::GameSession(GameMode m, ENetPeer* const ps[MAX_PLAYERS])
    : mode(m), playerCount(RuleOf(m).players)
{
    for (int i = 0; i < playerCount; ++i)
    {
        peers[i] = ps[i];
        peerIds[i] = ps[i]->connectID;
        team[i] = TeamOf(mode, (uint8_t)i);
    }
    // 配列の既定値が 0 では困るものをここで入れる（2人分の初期化子では足りなくなったため）
    for (int i = 0; i < MAX_PLAYERS; ++i)
    {
        tickBudget[i] = BURST_MAX;
        ResetAdaptiveBuffer(i);   // qMinWindow を 0xFFFFFFFF にする
    }
}

int GameSession::SlotOf(const ENetPeer* p) const
{
    for (int i = 0; i < playerCount; ++i)
        if (IsSamePeer(i, p)) return i;
    return -1;
}

bool GameSession::AnyDropped() const
{
    for (int i = 0; i < playerCount; ++i)
        if (dropped[i]) return true;
    return false;
}

int GameSession::LastTeamStanding() const
{
    int found = -1;
    for (int i = 0; i < playerCount; ++i)
    {
        if (!players[i].alive) continue;
        if (found < 0) found = team[i];
        else if (found != team[i]) return -1;   // 2チーム以上が生きている
    }
    return found;
}

int GameSession::TimeUpWinnerTeam() const
{
    int hp[MAX_TEAMS] = {};
    for (int i = 0; i < playerCount; ++i) hp[team[i]] += players[i].hp;

    int best = -1;
    bool tie = false;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
    {
        if (best < 0 || hp[t] > hp[best]) { best = t; tie = false; }
        else if (hp[t] == hp[best]) tie = true;
    }
    return tie ? -1 : best;
}

int GameSession::LeadingTeam() const
{
    int best = -1;
    bool tie = false;
    for (int t = 0; t < RuleOf(mode).teams; ++t)
    {
        if (best < 0 || teamRounds[t] > teamRounds[best]) { best = t; tie = false; }
        else if (teamRounds[t] == teamRounds[best]) tie = true;
    }
    return tie ? -1 : best;
}

void GameSession::Start()
{

    for (uint8_t i = 0; i < playerCount; i++)
    {
        GameStartPacket pkt{};
        pkt.playerID = i;
        pkt.graceMs = (uint32_t)(graceTicksSetting * 1000 / 60);
        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        enet_peer_send(peers[i], 0, ep);
        std::cout << "[GameSession] GameStart 送信 playerID=" << (int)i << "\n";
    }

    // パターン0(Open)は遮蔽が無く検証専用なので、通常の試合では選ばない。
    // playable が 0 になる将来の編集に備えて剰余のゼロ除算も塞いでおく
    uint8_t playable = (uint8_t)(MapPatternCount() - PATTERN_FIRST_PLAYABLE);
    activePattern = (playable > 0)
        ? (uint8_t)(PATTERN_FIRST_PLAYABLE + rand() % playable)
        : PATTERN_OPEN;
    ApplyMapPattern(activePattern);
    ResetRound();
    BroadcastMapData();
}

void GameSession::Update(ENetHost* host)
{
    if (finished) return;

    double now = NowMs();
    if (lastUpdateMs == 0.0) lastUpdateMs = now;
    simAccumMs += now - lastUpdateMs;
    lastUpdateMs = now;
    if (simAccumMs > 250.0) simAccumMs = 250.0;   // clamp after a stall

    // 下りの遅延キューは毎 tick 送り出す。以前は BroadcastGameState の中でしか
    // 送っていなかったので、インターバル中は止まっていた。ヒット結果とラウンド終了も
    // このキューを通るようになったので、止めるとキルの通知が届かなくなる
    FlushDown(NowMs());
    while (simAccumMs >= TICK_MS)
    {
        simAccumMs -= TICK_MS;

        if (inInterval)
        {
            if (++intervalTicks >= INTERVAL_TICKS)
            {
                ResetRound();
                inInterval = false;
                RoundStartPacket startPkt{};
                for (int i = 0; i < playerCount; ++i)
                {
                    if (!peers[i]) continue;
                    ENetPacket* ep = enet_packet_create(
                        &startPkt, sizeof(startPkt), ENET_PACKET_FLAG_RELIABLE);
                    enet_peer_send(peers[i], 0, ep);
                }
            }
            continue;
        }
        // 誰か1人でも切断中はシムを止め、猶予を減らしながら生きている側へ状況を送る。
        // 動かし続けると落ちた側が lastInput の使い回しで滑り、
        // 残った側は無抵抗の的を撃ててしまう。
        if (AnyDropped())
        {
            --graceTicks;
            // 予算も同時に減らす。復帰で余った分は予算に残るので、
            // 「実際に試合を止めた合計時間」で上限が掛かる
            if (graceBudgetTicks > 0) --graceBudgetTicks;

            if (graceTicks <= 0)
            {
                // 接続が残っているチームを数える。1つだけならそのチームの勝ち、
                // 1つも無ければ勝者を決めずに畳む（1対1では「残った側の勝ち／両者不在」）。
                // 2つ以上残る（3人以上の試合で一部だけ落ちた）ときの扱いは step2 で決める。
                // それまでは引き分けで畳む
                bool seen[MAX_TEAMS] = {};
                int  aliveTeam = -1, aliveTeams = 0;
                for (int i = 0; i < playerCount; ++i)
                {
                    if (dropped[i] || seen[team[i]]) continue;
                    seen[team[i]] = true;
                    aliveTeam = team[i];
                    ++aliveTeams;
                }

                if (aliveTeams == 0)
                {
                    std::cout << "[GameSession] grace expired. everyone gone\n";
                }
                else
                {
                    GameEndPacket gp{};
                    gp.winnerID = (aliveTeams == 1) ? (uint8_t)aliveTeam : MATCH_DRAW;
                    for (int i = 0; i < playerCount; ++i)
                    {
                        if (dropped[i]) continue;
                        ENetPacket* ep = enet_packet_create(
                            &gp, sizeof(gp), ENET_PACKET_FLAG_RELIABLE);
                        enet_peer_send(peers[i], 0, ep);
                    }
                    std::cout << "[GameSession] grace expired. team" << (int)gp.winnerID << " wins\n";
                }

                // 残ったピアも明示的に切る。GameEnd が届かないと
                // クライアントが死んだ試合に留まり、次の試合に古い接続が混ざる。
                // disconnect_later なので送信済みの信頼パケットは流し切られる。
                for (int i = 0; i < playerCount; ++i)
                    if (peers[i] && peers[i]->state == ENET_PEER_STATE_CONNECTED)
                        enet_peer_disconnect_later(peers[i], 0);
                finished = true;
                return;
            }

            // 初回は即座に、その後は毎秒。生きている側にだけ送る
            if (graceTicks == graceTicksSetting - 1 || graceTicks % 60 == 0)
            {
                PeerStatusPacket sp{};
                sp.disconnected = 1;
                sp.graceRemainMs = (uint16_t)(graceTicks * 1000 / 60);
                for (int i = 0; i < playerCount; ++i)
                {
                    if (dropped[i]) continue;
                    ENetPacket* ep = enet_packet_create(
                        &sp, sizeof(sp), ENET_PACKET_FLAG_RELIABLE);
                    enet_peer_send(peers[i], 0, ep);
                }
            }
            continue;
        }

        // ラウンド時間の消費。インターバル中と切断猶予中は上で continue しているので、
        // 「シムが実際に進んだ tick」だけが減る。猶予でラウンド時間は溶けない
        if (--roundTicks <= 0)
        {
            // 時間切れ。HP の多いチームの勝ち。同値は引き分けでスコアを増やさない
            int w = TimeUpWinnerTeam();

            std::cout << "[GameSession] round time up. winner=" << w << " hp=";
            for (int i = 0; i < playerCount; ++i)
                std::cout << (i ? "/" : "") << players[i].hp;
            std::cout << "\n";

            EndRound(w);
            // EndRound は finished か inInterval のどちらかを必ず立てる。
            // finished のときに抜けないと roundTicks が負のまま再入して二重終了する
            if (finished) return;
            continue;   // この tick はシムを進めない
        }

        TickSim();
        UpdateAdaptiveTimeDelay();
        BroadcastGameState(host);
        // 遅延 0 の分は今までどおり同じ tick のうちに送る。積んだ後の時刻で
        // 判定するために、時刻を取り直す
        FlushDown(NowMs());
    }
}

void GameSession::OnReceive(ENetPeer* peer, ENetPacket* packet)
{
    if (packet->dataLength < 1) return;

    PacketType type;
    std::memcpy(&type, packet->data, sizeof(PacketType));
    // どの席でもない接続は無視する（GameServer が HasPeer で振り分けているので普通は来ない）
    int senderID = SlotOf(peer);
    if (senderID < 0) return;

    if (type == PacketType::NetSim
        && packet->dataLength >= sizeof(NetSimPacket))
    {
        // 開発用。--allow-dev が無ければ無視する
        if (!allowDevPackets) return;

        NetSimPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));
        int t = pkt.targetID;
        if (t >= playerCount) return;
        // 上りと下りは別々の値。1つの値を両方へ掛けると往復で2倍になる
        simDownLatencyMs[t] = pkt.enabled ? (float)pkt.downLatencyMs : 0.0f;
        simDownJitterMs[t] = pkt.enabled ? (float)pkt.downJitterMs : 0.0f;
        simDownLossPct[t] = pkt.enabled ? (float)pkt.downLossPct : 0.0f;
        simUpLatencyMs[t] = pkt.enabled ? (float)pkt.upLatencyMs : 0.0f;
        simUpJitterMs[t] = pkt.enabled ? (float)pkt.upJitterMs : 0.0f;
        simUpLossPct[t] = pkt.enabled ? (float)pkt.upLossPct : 0.0f;
        // 対象の1人だけを劣化させる（非対称を作るため、ほかの全員はクリア）
        for (int o = 0; o < playerCount; ++o)
        {
            if (o == t) continue;
            simDownLatencyMs[o] = simDownJitterMs[o] = simDownLossPct[o] = 0.0f;
            simUpLatencyMs[o] = simUpJitterMs[o] = simUpLossPct[o] = 0.0f;
        }
        return;
    }

    if (type == PacketType::MapSelect && packet->dataLength >= sizeof(MapSelectPacket)) {
        // 開発用。開けたままだと改造クライアントが試合中に Open へ切り替えて
        // 相手の遮蔽物を消せてしまう
        if (!allowDevPackets) return;

        MapSelectPacket pkt{}; std::memcpy(&pkt, packet->data, sizeof(pkt));
        ApplyMapPattern(pkt.patternID);
        BroadcastMapData();
        return;
    }

    if (inInterval) return; // NetSim 以外はインターバル中無視

    // 猶予中はシムが止まっているので溜めても消費されない。
    // 溜め続けると復帰後に猶予の長さぶんだけ入力が遅れて適用される
    if (AnyDropped()) return;

    if (type == PacketType::PlayerInput
        && packet->dataLength >= sizeof(PlayerInputPacket))
    {
        PlayerInputPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));

        // 模擬回線（上り）。下りとは別の値で、ここ1か所でしか掛けない。
        // キューに残りがある間は設定を切っても積む。後から来た分を先に通すと順番が逆転する
        bool upSim = simUpLatencyMs[senderID] > 0.0f
            || simUpJitterMs[senderID] > 0.0f
            || simUpLossPct[senderID] > 0.0f;
        if (upSim || !inDelayQueue[senderID].empty())
        {
            if (simUpLossPct[senderID] > 0.0f
                && (rand() % 100) < (int)simUpLossPct[senderID]) return;
            double jit = (simUpJitterMs[senderID] > 0.0f)
                ? (rand() % ((int)simUpJitterMs[senderID] + 1)) : 0.0;
            inDelayQueue[senderID].push_back(
                { pkt, NowMs() + simUpLatencyMs[senderID] + jit });
            return;
        }

        ApplyPlayerInput(senderID, pkt);
        return;
    }
}

void GameSession::ApplyPlayerInput(int senderID, const PlayerInputPacket& pkt)
{
    // 模擬回線で遅らせた分は、積んだ時から状況が変わっていることがある。
    // インターバル中や切断中に解放された入力は OnReceive と同じく捨てる
    if (inInterval || AnyDropped()) return;

    // ここを通った時点を「届いた」とみなす。lastRecvTick も arrivalTick も
    // ここで記録されるので、模擬した上り遅延は queueWait に紛れ込まず
    // （巻き戻しでは RewindRttMs で1回だけ数える）、追い越しの判定も
    // 遅れて届いた現実どおりの状態を見る

    // クライアント申告値なので上限を設ける（大きく申告するほど過去へ巻き戻せて有利になるため）
    bufferTicks[senderID] = (pkt.bufferTicks > MAX_INTERP_TICKS)
        ? MAX_INTERP_TICKS : pkt.bufferTicks;
    if (pkt.tick > lastRecvTick[senderID]) lastRecvTick[senderID] = pkt.tick;

    // パケットの中身が丸ごと（いちばん新しい tick まで）推測で進めた後なら、
    // サーバーが入力の流れより先に出ている。連続したら TickSim が組み直す
    if (simStarted[senderID])
    {
        if (pkt.tick < nextTick[senderID]) lateRun[senderID]++;
        else lateRun[senderID] = 0;
    }

    // 推測の採点用に、いちばん新しいパケットの向きを覚えておく。
    // 1パケットに3tick分入っているので、直近2tickの差から回転の速さが出る
    if (pkt.tick >= recvAimTick[senderID])
    {
        recvAimTick[senderID] = pkt.tick;
        recvYaw[senderID][0] = pkt.yaw[0];
        recvYaw[senderID][1] = pkt.yaw[1];
    }

    for (int k = 0; k < 3; ++k)
    {
        if (pkt.tick < (uint32_t)k) break;
        uint32_t t = pkt.tick - k;
        SimInput in;
        in.buttons = pkt.buttons[k];
        in.yaw = pkt.yaw[k];
        in.pitch = pkt.pitch[k];
        if (simStarted[senderID] && t < nextTick[senderID])
        {
            // もう推測で進めた tick の本物。捨てる前に、推測がどれだけ外れていたかを数える
            JudgeGuess(senderID, t, in);
            continue;
        }
        inputQueue[senderID].emplace(t, QueuedInput{ in, serverSimTick, pkt.viewTick[k] });
    }
}

void GameSession::ResetAdaptiveBuffer(int i)
{
    holdDebt[i] = 0;
    holdRun[i] = 0;
    lateRun[i] = 0;
    payback[i] = 0;
    stallGuessed[i] = false;
    qMinWindow[i] = 0xFFFFFFFFu;
    windowTicks[i] = 0;
    shrinkPending[i] = false;
}

Angle16 GameSession::ExtrapolateYaw(int i, uint32_t tick) const
{
    // 最新パケットの直近2tick の差＝回転の速さ。延ばすのは MAX_HOLD_TICKS 先まで。
    // それより先は当てずっぽうになる
    int16_t rate = (int16_t)(recvYaw[i][0] - recvYaw[i][1]);
    uint32_t ahead = (tick > recvAimTick[i]) ? tick - recvAimTick[i] : 0;
    if (ahead > MAX_HOLD_TICKS) ahead = MAX_HOLD_TICKS;
    return (Angle16)(recvYaw[i][0] + rate * (int32_t)ahead);
}

void GameSession::RecordGuess(int i, uint32_t tick, const SimInput& used, uint8_t reuseButtons,
    Angle16 holdYaw)
{
    GuessEntry& e = guessLog[i][tick % GUESS_LOG];
    e.tick = tick;
    e.used = used;
    e.reuseButtons = reuseButtons;
    e.holdYaw = holdYaw;      // 裏で採点する別案：前の入力の向きのまま
    e.judged = false;
}

void GameSession::JudgeGuess(int i, uint32_t tick, const SimInput& real)
{
    GuessEntry& e = guessLog[i][tick % GUESS_LOG];
    // 推測していない tick か、冗長送信で同じ tick が2回目以降に届いた
    if (e.judged || e.tick != tick) return;
    e.judged = true;

    GuessStats& s = guessStats[i];
    s.judged++;

    const int MOVE = BTN_FWD | BTN_BACK | BTN_LEFT | BTN_RIGHT | BTN_JUMP;
    if ((real.buttons & MOVE) != (e.used.buttons & MOVE)) s.moveMiss++;
    // 推測では撃たないので、本人が撃っていたら外れ
    if ((real.buttons & BTN_SHOOT) != 0) s.fireMissMasked++;
    // 射撃ごと使い回していた場合に外れていたか（撃っていない弾、または撃ち漏らし）
    if ((real.buttons & BTN_SHOOT) != (e.reuseButtons & BTN_SHOOT)) s.fireMissReuse++;

    // 角度は一周で折り返すので、差は int16 で取る。
    // 本番は外挿（used.yaw）で、使い回し（holdYaw）は裏の比較
    int errHold = (int16_t)(real.yaw - e.holdYaw);
    int errExtrap = (int16_t)(real.yaw - e.used.yaw);
    if (errHold < 0) errHold = -errHold;
    if (errExtrap < 0) errExtrap = -errExtrap;
    s.aimErrHold += (uint64_t)errHold;
    s.aimErrExtrap += (uint64_t)errExtrap;
    if (errHold > AIM_MISS_UNITS) s.aimMissHold++;
    if (errExtrap > AIM_MISS_UNITS) s.aimMissExtrap++;
}

void GameSession::OnDisconnect(ENetPeer* peer)
{
    if (finished) return;

    // ENet はこのイベントを渡す前にピアを reset しており、connectID は既に 0。
    // そのため切断の判定だけはポインタで行う。差し替え済みの古いピアは
    // Reconnect で peers[] から外れているので、ここで一致しない
    int slot = -1;
    for (int i = 0; i < playerCount; ++i)
        if (peers[i] == peer) { slot = i; break; }
    if (slot < 0) return;

    if (dropped[slot]) return;   // 既に記録済み

    dropped[slot] = true;

    // この枠の接続は終わった。ENetPeer が再利用されても、パケットの
    // 振り分けで別人と一致しないよう識別子を落としておく
    peerIds[slot] = 0;

    // 猶予は試合全体の予算から切り出す。最初の切断で開始し、2人目が落ちても
    // 延長しない。予算が尽きていれば 0 のままなので、次の tick で試合が畳まれる
    if (graceTicks <= 0)
    {
        graceTicks = (graceBudgetTicks < graceTicksSetting)
            ? graceBudgetTicks : graceTicksSetting;
    }

    std::cout << "[GameSession] player" << slot
        << " disconnected. grace " << (graceTicks * 1000 / 60)
        << "ms (budget " << (graceBudgetTicks * 1000 / 60) << "ms)\n";
}

bool GameSession::HasPeer(ENetPeer* peer) const
{
    return SlotOf(peer) >= 0;
}

bool GameSession::IsFinished() const
{
    return finished;
}

void GameSession::Reconnect(int slot, ENetPeer* newPeer)
{
    peers[slot] = newPeer;
    peerIds[slot] = newPeer->connectID;
    dropped[slot] = false;

    // 全員戻っていれば猶予を解除して再開。まだ誰か落ちていれば計時を続ける
    if (!AnyDropped()) graceTicks = 0;

    // 復帰した側は tick を権威状態に貼り替えるので、サーバーも
    // このスロットの入力を次に届いたものから組み直す。
    // 生き残っていた側も、猶予のあいだ tick が進んでいないので同じ扱いにする。
    // ここを片側だけにすると、残った側の入力が猶予の長さぶん遅れ続ける
    for (int i = 0; i < playerCount; ++i)
    {
        inputQueue[i].clear();
        inDelayQueue[i].clear();   // 模擬回線（上り）で止めていた分も古い番号なので捨てる
        simStarted[i] = false;
        tickBudget[i] = BURST_MAX;
        queueWait[i] = 0;
        starveRun[i] = 0;
    }

    // 本人へ: playerID とラウンド数。GameStart と違いスポーンへは戻さない
    ResumeSessionPacket rp{};
    rp.playerID = (uint8_t)slot;
    rp.p0Rounds = (uint8_t)teamRounds[0];   // パケットの形は 1b で teamRounds に変える
    rp.p1Rounds = (uint8_t)teamRounds[1];
    rp.graceMs = (uint32_t)(graceTicksSetting * 1000 / 60);
    enet_peer_send(newPeer, 0,
        enet_packet_create(&rp, sizeof(rp), ENET_PACKET_FLAG_RELIABLE));

    // 全員そろったら、ほかの全員へ復帰を知らせる。
    // まだ誰か落ちていれば、切断中の表示を出したままにする
    if (!AnyDropped())
    {
        PeerStatusPacket sp{};
        sp.disconnected = 0;
        sp.graceRemainMs = 0;
        for (int i = 0; i < playerCount; ++i)
        {
            if (i == slot) continue;
            enet_peer_send(peers[i], 0,
                enet_packet_create(&sp, sizeof(sp), ENET_PACKET_FLAG_RELIABLE));
        }
    }

    // 障害物を失っているので配り直す
    BroadcastMapData();

    std::cout << "[GameSession] player" << slot << " reconnected\n";
}

void GameSession::BroadcastGameState(ENetHost* host)
{
    double now = NowMs();

    for (int i = 0; i < playerCount; ++i)
    {
        // Packet loss simulation (NetSim, down). GameState だけが対象。
        // ヒット結果などの信頼パケットは実際の回線でも再送されるので落とさない
        if (simDownLossPct[i] > 0.0f && (rand() % 100) < (int)simDownLossPct[i]) continue;

        GameStatePacket pkt{};
        // --- shared part: both players' render positions / HP / ATD debug ---
        pkt.lastSeq0 = lastAppliedTick[0];
        pkt.lastSeq1 = lastAppliedTick[1];
        // この位置が何 tick 目のものか。履歴（SaveHistoryTick）と同じ番号なので、
        // クライアントが「見ていた tick」を申告すれば、同じ位置へ巻き戻せる
        pkt.serverTick = serverSimTick;
        pkt.p0x = players[0].x; pkt.p0y = players[0].y; pkt.p0z = players[0].z;
        pkt.p1x = players[1].x; pkt.p1y = players[1].y; pkt.p1z = players[1].z;
        pkt.p0yaw = (uint16_t)lastInput[0].yaw;
        pkt.p1yaw = (uint16_t)lastInput[1].yaw;
        pkt.p0pitch = (uint16_t)lastInput[0].pitch;
        pkt.p1pitch = (uint16_t)lastInput[1].pitch;
        pkt.p0Fired = firedFlag[0] ? 1 : 0;
        pkt.p1Fired = firedFlag[1] ? 1 : 0;
        pkt.p0hp = players[0].hp;
        pkt.p1hp = players[1].hp;
        pkt.atdDeltaMs = (uint32_t)atdDeltaMs;
        pkt.atdInteracting = interacting ? 1 : 0;
        pkt.atdFasterID = (uint8_t)fasterID;
        pkt.roundRemainTicks = (uint16_t)(roundTicks > 0 ? roundTicks : 0);

        // --- per-receiver part: sequence + authoritative state ---
        pkt.seq = ++gameStateSeq[i];
        pkt.authTick = lastAppliedTick[i];
        pkt.auth.px = simState[i].pos.x.raw;
        pkt.auth.py = simState[i].pos.y.raw;
        pkt.auth.pz = simState[i].pos.z.raw;
        pkt.auth.vx = simState[i].vel.x.raw;
        pkt.auth.vy = simState[i].vel.y.raw;
        pkt.auth.vz = simState[i].vel.z.raw;
        pkt.auth.onGround = simState[i].onGround ? 1 : 0;
        pkt.auth.prevJump = simState[i].prevJump ? 1 : 0;
        pkt.auth.wNextFireTick = weapon[i].nextFireTick;
        pkt.auth.wReloadEndTick = weapon[i].reloadEndTick;
        pkt.auth.wAmmo = weapon[i].ammo;
        pkt.auth.wReserve = weapon[i].reserve;
        pkt.auth.wWeaponId = weapon[i].weaponId;
        pkt.auth.wPrevReload = weapon[i].prevReload ? 1 : 0;

        // ATD と NetSim の下り遅延は QueueDown の中で掛かる
        QueueDown(i, &pkt, sizeof(pkt), ENET_PACKET_FLAG_UNSEQUENCED, now);
    }

    // 全員分のパケットを作り終えてからクリアする
    for (int i = 0; i < playerCount; ++i) firedFlag[i] = false;
}

void GameSession::QueueDown(int i, const void* data, size_t size, uint32_t flags, double nowMs)
{
    DelayedPacket dp{};
    if (size > sizeof(dp.data)) return;   // 枠に収まらない物は通さない（上の static_assert で防いでいる）
    std::memcpy(dp.data, data, size);
    dp.size = (uint16_t)size;
    dp.flags = flags;

    // Delay = ATD (faster side only) + sim down latency + sim down jitter.
    // 先入れ先出しで送るので、ここで引いた値が前のパケットより短くても追い越さない
    double jit = (simDownJitterMs[i] > 0.0f) ? (rand() % ((int)simDownJitterMs[i] + 1)) : 0.0;
    dp.sendAtMs = nowMs + (i == fasterID ? atdDeltaMs : 0.0) + simDownLatencyMs[i] + jit;
    delayQueue[i].push_back(dp);
}

void GameSession::FlushDown(double nowMs, bool everything)
{
    for (int i = 0; i < playerCount; ++i)
    {
        auto& dq = delayQueue[i];
        // 落ちている相手には送れない。戻ってきた時は ResumeSession で状態を渡し直す
        if (!peers[i] || dropped[i]) { dq.clear(); continue; }

        while (!dq.empty() && (everything || dq.front().sendAtMs <= nowMs))
        {
            const DelayedPacket& dp = dq.front();
            ENetPacket* ep = enet_packet_create(dp.data, dp.size, dp.flags);
            enet_peer_send(peers[i], 0, ep);
            dq.pop_front();
        }
    }
}

void GameSession::UpdateAdaptiveTimeDelay()
{
    const double tickMs = 1000.0 / 60.0;

    // ATD は2人用の作り（速い側を1人決めて、その配信を遅らせる）。
    // 3人以上では速い側が1人に決まらないので、step6 で作り直すまで掛けない
    if (playerCount != 2)
    {
        atdDeltaMs = 0.0;
        interacting = false;
        return;
    }

    // 速い側（RTT小）を判定
    fasterID = (DownLatencyMs(0) <= DownLatencyMs(1)) ? 0 : 1;


    float dx = players[0].x - players[1].x;
    float dz = players[0].z - players[1].z;
    float dist = std::sqrt(dx * dx + dz * dz);
    bool interact = (dist <= ENGAGE_RANGE) && !RayBlocked(0, 1);  // 距離＋視線
    if (interact)
    {
        interacting = true;
        interactTimerMs = ATD_HYSTERESIS_MS;
    }
    else if (interacting)
    {
        interactTimerMs -= tickMs;
        if (interactTimerMs <= 0.0) interacting = false;
    }
    // Δ目標：交戦中は片道latency差、非交戦は0
    double targetDelta = 0.0;
    if (interacting)
    {
        targetDelta = DownLatencyMs(1 - fasterID) - DownLatencyMs(fasterID); // down-link差
        if (targetDelta > ATD_MAX_MS) targetDelta = ATD_MAX_MS;
        if (targetDelta < 0.0) targetDelta = 0.0;
    }

    // ramp（急変防止）
    double rampStep = tickMs * (ATD_MAX_MS / ATD_RAMP_MS);
    double diff = targetDelta - atdDeltaMs;
    if (diff > rampStep) diff = rampStep;
    if (diff < -rampStep) diff = -rampStep;
    atdDeltaMs += diff;
    if (atdDeltaMs < 0.0) atdDeltaMs = 0.0;
}

/// @brief ATD 適用「前」の下り片道遅延。ATD 自身の制御入力なので、
///        ここに atdDeltaMs を足してはいけない（自己参照で発振する）。
///        上りの模擬遅延も足さない。ATD は下りの遅延差で動く設計で、
///        作り直しは 2vs2 の時に回している。
///        クライアントが実際に受けている総遅延が要るときは RewindRttMs を使う。
double GameSession::DownLatencyMs(int i) const
{
    return peers[i]->roundTripTime * 0.5 + simDownLatencyMs[i];
}
double GameSession::RewindRttMs(int i) const
{
    // 往復 = 実測 RTT + 模擬の下り + 模擬の上り。どれも1回ずつ数える。
    // ENet の RTT はライブラリ内部の ping で測るので、アプリ側で遅らせた分は含まない。
    // 模擬の上りは解放した時点を到着として扱うので、queueWait にも入らない。
    // ATD は「速い側」の配信を遅らせて体感差を均す。その遅延ぶんだけ
    // クライアントが見ている絵も過去になるので、巻き戻しに含める。
    return (double)peers[i]->roundTripTime
        + simDownLatencyMs[i] + simUpLatencyMs[i]
        + ((i == fasterID) ? atdDeltaMs : 0.0);
}

void GameSession::ApplyMapPattern(uint8_t id)
{
    activePattern = id;
    mapObstacles.clear();
    simWorld.obstacles.clear();
    for (const MapObstacle& o : GetMapPattern(id))
    {
        // LoS 用（float・サーバー専用）
        mapObstacles.push_back({
            Fixed::FromRaw(o.cx - o.hx).ToFloat(), Fixed::FromRaw(o.cy - o.hy).ToFloat(), Fixed::FromRaw(o.cz - o.hz).ToFloat(),
            Fixed::FromRaw(o.cx + o.hx).ToFloat(), Fixed::FromRaw(o.cy + o.hy).ToFloat(), Fixed::FromRaw(o.cz + o.hz).ToFloat() });

        // シム用（fixed・決定論）
        FxAABB b;
        b.min = { Fixed::FromRaw(o.cx - o.hx), Fixed::FromRaw(o.cy - o.hy), Fixed::FromRaw(o.cz - o.hz) };
        b.max = { Fixed::FromRaw(o.cx + o.hx), Fixed::FromRaw(o.cy + o.hy), Fixed::FromRaw(o.cz + o.hz) };
        simWorld.obstacles.push_back(b);
    }
}

void GameSession::BroadcastMapData()
{
    MapDataPacket pkt{};
    pkt.patternID = activePattern;
    const auto& obs = GetMapPattern(activePattern);
    pkt.count = (uint8_t)(obs.size() < MAX_OBSTACLES ? obs.size() : MAX_OBSTACLES);
    for (int i = 0; i < pkt.count; ++i) pkt.obstacles[i] = obs[i];
    for (int i = 0; i < playerCount; ++i) {
        if (!peers[i]) continue;
        ENetPacket* ep = enet_packet_create(&pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        enet_peer_send(peers[i], 0, ep);
    }
}

bool GameSession::RayBlocked(int a, int b) const
{
    // 目の高さで見る。胸の高さだと、上端が胸より高く目より低い障害物
    // （Ledge の台2など）で「撃ち合えるのに交戦と判定されない」場所ができる。
    // ATD が入らなければ速い側の有利がそのまま残るので、
    // 判定は「見えているか」に寄せて、入りそこねるより入りすぎる側に倒す
    const float eye = SimConst::EYE_HEIGHT.ToFloat();
    float ox = players[a].x, oy = players[a].y + eye, oz = players[a].z;
    float ex = players[b].x, ey = players[b].y + eye, ez = players[b].z;

    float dx = ex - ox, dy = ey - oy, dz = ez - oz;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-3f) return false;
    dx /= dist; dy /= dist; dz /= dist;
    for (const AABB& o : mapObstacles)
        if (o.Intersects(ox, oy, oz, dx, dy, dz, dist)) return true;
    return false;
}

void GameSession::ResolveShot(int shooter, const FireEvent& fire)
{
    // 撃てる相手が1人も生きていなければ何もしない（今までの「相手が倒れていたら何もしない」と同じ）
    bool anyTarget = false;
    for (int t = 0; t < playerCount; ++t)
        if (t != shooter && players[t].alive) { anyTarget = true; break; }
    if (!anyTarget) return;

    // 原点：撃った側の権威位置 + 目の高さ（詐称不可）
    FxVec3 eye = simState[shooter].pos;
    eye.y += SimConst::EYE_HEIGHT;
    float ox = eye.x.ToFloat(), oy = eye.y.ToFloat(), oz = eye.z.ToFloat();
    float dx = fire.dir.x.ToFloat(), dy = fire.dir.y.ToFloat(), dz = fire.dir.z.ToFloat();

    // --- ラグ補償：相手を「撃った側が見ていた瞬間」へ巻き戻す ---
    // 以前は 補間遅れ + 往復遅延 + キュー待ち を足した推定値で巻き戻していた。
    // 項目ごとの端数が積み上がって 1〜2tick ずれるので、クライアントが
    // 「画面に出していた相手はサーバーの何 tick 目か」を申告する方式に替えた。
    // 推定値は、申告が無いとき（ボット）の代わりと、申告を信用する範囲の基準に使う
    const double nowT = (double)serverSimTick;
    const double baseBack = RewindRttMs(shooter) / TICK_MS + (double)queueWait[shooter];
    const double estBack = baseBack + (double)bufferTicks[shooter];

    ViewStats& vs = viewStats[shooter];
    vs.shots++;

    double back = estBack;
    double declView = 0.0;   // 診断用：申告そのもの（切り詰め前）
    if (viewTick[shooter] != 0)
    {
        declView = (double)viewTick[shooter] / (double)VIEW_TICK_ONE;
        back = nowT - declView;
        vs.declared++;
        vs.sumDiff += back - estBack;
        vs.sumAbs += std::fabs(back - estBack);

        // 申告値なので範囲を絞る。不正に使えるのは古い側だけ（古い tick を申告するほど、
        // 相手が隠れる前の位置を撃てる）。古い側の上限は、サーバーが測った回線とキュー待ち
        // （baseBack）に、補間の遅れの上限（MAX_INTERP_TICKS）と VIEW_SLACK_TICKS を足した所。
        // 新しい側は推定を基準にしない。EC2 では推定が実際より大きくなる場面があり
        // （1試合で 146発中 53発）、正しい申告を古い側へ切り詰めて幽霊ヒットを出していた。
        // 新しい側は物理的な下限だけを見る：この入力がサーバーに届いた tick
        // （＝今から queueWait 前）より新しい相手は、画面に出ていたはずがない
        const double lo = (double)queueWait[shooter];
        const double hi = baseBack + (double)MAX_INTERP_TICKS + (double)VIEW_SLACK_TICKS;
        if (back < lo) { back = lo; vs.clamped++; }
        else if (back > hi) { back = hi; vs.clamped++; }
    }

    // 履歴の範囲に収める。新しい端は 1tick 前（この tick の位置は TickSim の最後に保存する）
    if (back < 1.0) back = 1.0;
    if (back > (double)MAX_REWIND_TICKS) back = (double)MAX_REWIND_TICKS;
    double viewT = nowT - back;
    if (viewT < 0.0) viewT = 0.0;

    // tick の途中は前後の履歴を補間する。クライアントの描画と同じ線形補間
    const uint32_t t0 = (uint32_t)viewT;
    const float frac = (float)(viewT - (double)t0);
    const WeaponDef& wd = GetWeaponDef(weapon[shooter].weaponId);

    // 撃った人以外の全員を調べ、最初に当たった1人だけにダメージを与える。
    // 1対1では相手が1人なので今までと同じ。いちばん手前の敵を選ぶことと、
    // 味方を外すこと（同士討ちなし）は step2 で入れる
    for (int target = 0; target < playerCount; ++target)
    {
        if (target == shooter || !players[target].alive) continue;

        const FxVec3 ha = players[target].GetPositionAtTick(t0);
        const FxVec3 hb = players[target].GetPositionAtTick(t0 + 1);
        const float rx = ha.x.ToFloat() + (hb.x.ToFloat() - ha.x.ToFloat()) * frac;
        const float ry = ha.y.ToFloat() + (hb.y.ToFloat() - ha.y.ToFloat()) * frac;
        const float rz = ha.z.ToFloat() + (hb.z.ToFloat() - ha.z.ToFloat()) * frac;

        // 巻き戻した位置で判定し、終わったら現在位置へ戻す
        float sx = players[target].x, sy = players[target].y, sz = players[target].z;
        players[target].x = rx;
        players[target].y = ry;
        players[target].z = rz;
        players[target].UpdateColliders();

        bool head = players[target].headAabb.Intersects(ox, oy, oz, dx, dy, dz, BULLET_MAX_DIST);
        bool body = !head && players[target].bodyAabb.Intersects(ox, oy, oz, dx, dy, dz, BULLET_MAX_DIST);

        // 位置を戻す
        players[target].x = sx; players[target].y = sy; players[target].z = sz;
        players[target].UpdateColliders();

        if (!head && !body) continue;

        // 遮蔽チェック：命中していても、間に障害物があれば無効にする。
        // これが無いと壁越しに撃ち抜けてしまい、カバーが機能しない。
        // 判定は巻き戻した位置で行っているので、遮蔽も同じ位置を基準に見る。
        bool covered = false;
        {
            float tx = rx;
            float ty = ry + Hitbox::COVER_AIM_HEIGHT;   // 胴の中心あたり
            float tz = rz;
            float vx = tx - ox, vy = ty - oy, vz = tz - oz;
            float distToTarget = std::sqrt(vx * vx + vy * vy + vz * vz);
            for (const AABB& o : mapObstacles)
                if (o.Intersects(ox, oy, oz, dx, dy, dz, distToTarget)) { covered = true; break; }
        }
        if (covered) continue;

        int dmg = head ? wd.headDamage : wd.bodyDamage;
        players[target].hp -= dmg;
        if (players[target].hp < 0) players[target].hp = 0;
        // 診断用：クライアントの [Late] 行と tick で突き合わせる。申告のある射撃（人間）だけ出す
        if (viewTick[shooter] != 0)
            std::printf("[Hit] p%d tick=%u view=%.2f used=%.2f est=%.2f rtt=%u qw=%u pos=(%.3f,%.3f,%.3f) eye=(%.3f,%.3f,%.3f) %s\n",
                shooter, lastAppliedTick[shooter], declView, viewT, nowT - estBack,
                peers[shooter]->roundTripTime, queueWait[shooter],
                rx, ry, rz, ox, oy, oz, head ? "head" : "body");

        HitResultPacket hit{};
        hit.targetID = (uint8_t)target;
        hit.damage = dmg; hit.isHeadshot = head; hit.remainingHP = players[target].hp;
        // 撃った側の tick 番号。TickSim が WeaponStep の直後に lastAppliedTick へ入れている。
        // クライアントは自分の命中予測とこの番号で突き合わせる
        hit.fireTick = lastAppliedTick[shooter];
        // GameState と同じ下りのキューに通す。NetSim と ATD の遅延が同じだけ掛かり、
        // この tick の GameState より必ず先に届く
        double hitNow = NowMs();
        for (int p = 0; p < playerCount; ++p)
            QueueDown(p, &hit, sizeof(hit), ENET_PACKET_FLAG_RELIABLE, hitNow);

        if (players[target].hp == 0)
        {
            players[target].alive = false;
            // 生き残りが1チームだけになったらラウンド終了。1対1では撃った側の勝ち
            int w = LastTeamStanding();
            if (w >= 0) EndRound(w);
        }
        return;   // 1発で当たるのは1人だけ
    }
}

void GameSession::EndRound(int winnerTeam)
{
    // 引き分けでもラウンドは消化したものとして数える。
    // これが無いと無効ラウンドが無限に続き、試合が終わらない
    roundsPlayed++;

    // winnerTeam < 0 は引き分け。どのチームのスコアも加算しない
    if (winnerTeam >= 0 && winnerTeam < MAX_TEAMS) teamRounds[winnerTeam]++;

    // ラウンド終了を全員へ通知
    RoundEndPacket rp{};
    rp.roundWinnerID = (winnerTeam < 0) ? ROUND_DRAW : (uint8_t)winnerTeam;
    rp.p0Rounds = (uint8_t)teamRounds[0];   // パケットの形は 1b で teamRounds に変える
    rp.p1Rounds = (uint8_t)teamRounds[1];
    rp.intervalMs = (uint16_t)(INTERVAL_TICKS * 1000 / 60);
    // ヒット結果と同じ下りのキューに通す。直接送ると、遅延が掛かっている時に
    // ラウンド終了がキルのヒット結果を追い越し、クライアントが HP を戻した後で
    // 「残り HP 0」が届いてしまう
    double endNow = NowMs();
    for (int p = 0; p < playerCount; ++p)
        QueueDown(p, &rp, sizeof(rp), ENET_PACKET_FLAG_RELIABLE, endNow);

    // 先取到達、または消化ラウンド上限で試合終了
    const ModeRule& rule = RuleOf(mode);
    bool matchOver = (roundsPlayed >= rule.maxRounds);
    for (int t = 0; t < rule.teams; ++t)
        if (teamRounds[t] >= rule.roundsToWin) matchOver = true;

    if (matchOver)
    {
        // 試合の勝者はラウンド勝者ではなくスコアから導出する。
        // 上限で終わる場合は誰も先取していないので、スコア比較でしか決まらない
        GameEndPacket gp{};
        int w = LeadingTeam();
        gp.winnerID = (w < 0) ? MATCH_DRAW : (uint8_t)w;

        std::cout << "[GameSession] match over. score=";
        for (int t = 0; t < rule.teams; ++t)
            std::cout << (t ? "-" : "") << teamRounds[t];
        std::cout << " played=" << roundsPlayed
            << " winner=" << (int)gp.winnerID << "\n";

        // 待つ・縮める・推測の回数と、推測の採点。
        for (int i = 0; i < playerCount; ++i)
        {
            const GuessStats& s = guessStats[i];
            double n = s.judged ? (double)s.judged : 1.0;
            double degHold = (s.aimErrHold / n) * 360.0 / 65536.0;
            double degExtrap = (s.aimErrExtrap / n) * 360.0 / 65536.0;
            std::cout << "[GameSession] p" << i
                << " hold=" << holdCount[i] << " shrink=" << shrinkCount[i]
                << " payback=" << paybackCount[i]
                << " guess=" << starveCount[i] << " judged=" << s.judged
                << " move=" << s.moveMiss
                << " fire(masked/reuse)=" << s.fireMissMasked << "/" << s.fireMissReuse
                << " aim>1deg(hold/extrap)=" << s.aimMissHold << "/" << s.aimMissExtrap
                << " aimErr(hold/extrap)=" << (int)(degHold * 100 + 0.5) / 100.0
                << "/" << (int)(degExtrap * 100 + 0.5) / 100.0 << "deg\n";

            // 巻き戻し先の申告。vsEstimate は「申告 − 推定」の平均と、絶対値の平均（tick）。
            // 正の値＝推定では巻き戻しが足りていなかった
            const ViewStats& v = viewStats[i];
            double vn = v.declared ? (double)v.declared : 1.0;
            std::cout << "[GameSession] p" << i
                << " view: shots=" << v.shots << " declared=" << v.declared
                << " clamped=" << v.clamped
                << " vsEstimate(avg/abs)=" << std::round(v.sumDiff / vn * 100.0) / 100.0
                << "/" << std::round(v.sumAbs / vn * 100.0) / 100.0 << "tick\n";
        }

        // 試合終了は直接送り、直後に接続を切る。キューに残した分（最後のヒット結果と
        // ラウンド終了）は二度と送れなくなるので、遅延を待たずにここで全部出す
        FlushDown(endNow, true);

        for (int i = 0; i < playerCount; ++i)
        {
            if (!peers[i]) continue;
            ENetPacket* ep = enet_packet_create(&gp, sizeof(gp), ENET_PACKET_FLAG_RELIABLE);
            enet_peer_send(peers[i], 0, ep);
        }
        // 残ったピアも明示的に切る。GameEnd が届かないと
        // クライアントが死んだ試合に留まり、次の試合に古い接続が混ざる。
        // disconnect_later なので送信済みの信頼パケットは流し切られる。
        for (int i = 0; i < playerCount; ++i)
            if (peers[i] && peers[i]->state == ENET_PEER_STATE_CONNECTED)
                enet_peer_disconnect_later(peers[i], 0);
        finished = true;
    }
    else
    {
        inInterval = true;
        intervalTicks = 0;
    }
}

void GameSession::DrainUplink(double nowMs)
{
    // 先入れ先出し。先頭が解放前なら後ろも待たせる（下りの delayQueue と同じ）。
    // 順番を入れ替えないので、揺れはパケットの塊として届く
    for (int i = 0; i < playerCount; ++i)
    {
        auto& dq = inDelayQueue[i];
        while (!dq.empty() && dq.front().releaseAtMs <= nowMs)
        {
            ApplyPlayerInput(i, dq.front().pkt);
            dq.pop_front();
        }
    }
}

void GameSession::TickSim()
{
    // 模擬回線（上り）で止めていた入力のうち、解放時刻が来た分を「今届いた」ことにする。
    // serverSimTick を進める前に行うのは、普通に届いた入力と到着 tick を揃えるため
    DrainUplink(NowMs());

    serverSimTick++;

    for (int i = 0; i < playerCount; ++i)
    {
        auto& q = inputQueue[i];

        // 溜まりすぎ。待つ処理がバッファを揺れに必要な深さに保つので、
        // QUEUE_RESYNC を超えるキューは揺れの吸収ではなく、詰まりの後に
        // まとめて届いた古い入力の溜まり。縮めるのは1秒に1tick なので、
        // 残すとその分の入力遅延が何十秒も続く（EC2 で 380ms が約20秒）。
        // 最新側で組み直して捨てる
        if (q.size() > QUEUE_RESYNC)
        {
            q.clear();
            simStarted[i] = false;
            starveRun[i] = 0;
            std::cout << "[GameSession] input resync p" << i << " (backlog)\n";
            continue;
        }

        if (!simStarted[i])
        {
            if (q.size() < QUEUE_TARGET) continue;

            // 最新側から数えて QUEUE_TARGET 個目から始め、それより古い分は捨てる。
            // 組み直しは回線が詰まった直後に起きるので、待っている間に
            // 遅れた入力がまとめて届いている。最古から始めると、詰まっていた
            // 時間がそのままキューの深さ＝入力遅延として残り、
            // 追いつきは tickBudget で絞ってあるので後から吸い出すこともできない
            uint32_t newest = q.rbegin()->first;
            uint32_t start = newest - (uint32_t)(QUEUE_TARGET - 1);
            q.erase(q.begin(), q.lower_bound(start));
            nextTick[i] = start;
            simStarted[i] = true;
            // ラウンド開始・復帰・組み直しはすべてここを通るので、
            // 待った量の記録もここで一度だけ初期化すれば足りる
            ResetAdaptiveBuffer(i);
        }

        if (tickBudget[i] < BURST_MAX) tickBudget[i]++;

        // 縮めるかどうか。消費する直前のキューの長さの最小値を SHRINK_WINDOW_TICKS の間取り、
        // 2 以上なら、その間ずっと1つ余っていた＝1tick 浅くしても間に合った。
        // 次の tick に2つ消費して1tick 縮める（以前の QUEUE_MAX の代わり）
        if (q.size() < qMinWindow[i]) qMinWindow[i] = (uint32_t)q.size();
        if (++windowTicks[i] >= SHRINK_WINDOW_TICKS)
        {
            if (qMinWindow[i] >= 2) shrinkPending[i] = true;
            qMinWindow[i] = 0xFFFFFFFFu;
            windowTicks[i] = 0;
        }

        // 2つ消費するのは、1秒間ずっと余っていた（縮める）か、
        // 推測で抜けた詰まりで待った分を返す（payback）とき
        int want = (shrinkPending[i] || payback[i] > 0) ? 2 : 1;
        int consume = (want < tickBudget[i]) ? want : tickBudget[i];

        for (int c = 0; c < consume; ++c)
        {
            SimInput in = lastInput[i];
            auto it = q.find(nextTick[i]);
            if (it != q.end())
            {
                in = it->second.in;
                lastInput[i] = in;
                queueWait[i] = serverSimTick - it->second.arrivalTick;
                viewTick[i] = it->second.viewTick;   // この入力を作った時に見ていた tick
                q.erase(it);
                starveRun[i] = 0;
                // 詰まりが明けた。その詰まりで待ったのに結局推測していたなら、
                // 待った分は何の役にも立っていない。1秒に1tick ずつ縮めるのを待たず、
                // 次の tick から2つずつ消費してすぐ返す（待った回数だけ tickBudget が
                // 回復しているので、シムが実時間より先に出ることはない）
                if (stallGuessed[i])
                {
                    payback[i] += holdRun[i];
                    stallGuessed[i] = false;
                }
                holdRun[i] = 0;          // 本物が来たので、次の遅れはまた最大まで待てる
                if (c == 1)
                {
                    // 2つ目も本物の入力で進めた＝1tick 返した／縮めた
                    if (payback[i] > 0) { payback[i]--; paybackCount[i]++; }
                    else { shrinkPending[i] = false; shrinkCount[i]++; }
                    if (holdDebt[i] > 0) holdDebt[i]--;
                }
            }
            else
            {
                // 縮めるための2つ目が無いなら、推測してまで進めない。次の tick にまた試す
                if (c > 0) break;

                // この tick 以降を1つも受け取っていない＝失われたのではなく遅れているだけ。
                // このプレイヤーをこの tick だけ進めずに待つ。上限は2つ。
                // ・1回の詰まりにつき MAX_HOLD_TICKS まで（連続回数）。合計だけで数えると、
                //   遅延が一段増えた時に追いつくために待った分が残り、揺れの分を待てなくなる
                // ・待った合計が MAX_HOLD_DEBT まで。1回ごとの上限だけだと、パケットが
                //   途切れ途切れに届く詰まりで1回ずつは短く済み、遅延が際限なく積み上がる
                //   （EC2 で 70tick＝1.2秒）。合計は組み直しで 0 に戻る
                // 本物の入力で進めるので、自分の画面が引き戻されることも、
                // 撃っていない弾が出ることもない。進めないぶん tickBudget が1回復し、
                // 揺れが収まったら縮めるのに使う（シムが実時間より先に出ることはない）
                bool late = lastRecvTick[i] < nextTick[i];
                if (late && holdRun[i] < MAX_HOLD_TICKS && holdDebt[i] < MAX_HOLD_DEBT)
                {
                    holdRun[i]++;
                    holdDebt[i]++;
                    holdCount[i]++;
                    break;
                }

                // ここから推測。待つ上限を超えたか、パケット自体が失われた。
                // 前の入力を使い回すが、射撃だけは外す。本人の入力なしに弾は出さない。
                // 視点は直近の回転の速さのまま延ばす。EC2 の実プレイで、使い回しより
                // 誤差が約半分だった（4.0° → 1.9〜2.6°）。使い回しは裏で採点を続ける。
                // 遅れて届いた本物は t < nextTick で捨てられる前に JudgeGuess で採点される
                starveCount[i]++;
                stallGuessed[i] = true;
                uint8_t reuseButtons = in.buttons;
                Angle16 holdYaw = in.yaw;
                in.buttons = (uint8_t)(in.buttons & ~BTN_SHOOT);
                in.yaw = ExtrapolateYaw(i, nextTick[i]);
                RecordGuess(i, nextTick[i], in, reuseButtons, holdYaw);

                // 追い越しの判定は2通り。
                // ・届くパケットが丸ごと推測済みの tick ばかり、が LATE_RESYNC_PACKETS 回続いた。
                //   入力は届き続けているのに間に合わない＝流れより先に出ている。詰まりの間は
                //   何も届かないので揺れとは取り違えない。15tick 未満のずれもすぐ拾える
                // ・受信済みの最新 tick から OVERRUN_TICKS 以上先へ出た（何も届かない場合の保険）。
                // 1tick 届いていないだけなら回線の揺れで、遅れて届いた分は
                // t < nextTick で捨てられ、次の到着から普通に続く
                bool overrun = (lateRun[i] >= LATE_RESYNC_PACKETS)
                    || ((lastRecvTick[i] != 0)
                        && (lastRecvTick[i] + OVERRUN_TICKS < nextTick[i]));

                if (overrun || ++starveRun[i] >= STARVE_RESYNC_TICKS)
                {
                    inputQueue[i].clear();
                    simStarted[i] = false;
                    starveRun[i] = 0;
                    std::cout << "[GameSession] input resync p" << i
                        << (overrun ? " (overrun)" : " (starved)") << "\n";
                }
            }

            SimStep(simState[i], in, simWorld);
            FireEvent fire = WeaponStep(weapon[i], in, nextTick[i]);

            lastAppliedTick[i] = nextTick[i];
            nextTick[i]++;
            tickBudget[i]--;                 // 進めた分だけクレジットを消費

            if (fire.fired) { ResolveShot(i, fire); firedFlag[i] = true; }
        }

        players[i].x = simState[i].pos.x.ToFloat();
        players[i].y = simState[i].pos.y.ToFloat();
        players[i].z = simState[i].pos.z.ToFloat();
        players[i].UpdateColliders();
    }

    // 全プレイヤーの位置を今回の serverSimTick で履歴保存（発砲判定より後）
    for (int i = 0; i < playerCount; ++i)
        players[i].SaveHistoryTick(serverSimTick, simState[i].pos);
}

void GameSession::ResetRound()
{
    for (int i = 0; i < playerCount; ++i)
    {
        players[i].hp = 100;
        players[i].alive = true;

        simState[i] = SimState{};
        simState[i].pos = { Fixed::FromInt(SPAWN_XZ[i][0]), Fixed::FromInt(-1),
        Fixed::FromInt(SPAWN_XZ[i][1]) };
        players[i].x = simState[i].pos.x.ToFloat();
        players[i].y = simState[i].pos.y.ToFloat();
        players[i].z = simState[i].pos.z.ToFloat();
        players[i].UpdateColliders();

        // Re-sync to whatever tick the client resumes at
        inputQueue[i].clear();
        simStarted[i] = false;
        lastAppliedTick[i] = 0;      // 状態をリセットしたので tick 番号も無効にする
        lastInput[i] = SimInput{};
        WeaponInit(weapon[i], weapon[i].weaponId);
        tickBudget[i] = BURST_MAX;   // ラウンド開始時は貯金満タン
        starveRun[i] = 0;            // 番号を組み直すので連続カウントも畳む
    }

    roundTicks = ROUND_TICKS;   // インターバル終了時に呼ばれるのでここだけで足りる
    atdDeltaMs = 0.0;
    interacting = false;
    for (int i = 0; i < playerCount; ++i)
        inDelayQueue[i].clear(); // 前のラウンドの tick 番号なので持ち越さない
}
