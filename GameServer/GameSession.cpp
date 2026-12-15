/**
 * @file GameSession.cpp
 * @brief GameSession の実装。入力受信・当たり判定・勝敗判定を行う。
 */
#include "GameSession.h"
#include "Net/Packets.h"
#include"Sim/Fixed.h"
#include "Net/SecureEnet.h"
#include <enet/enet.h>
#include <cstring>
#include <iostream>
#include<chrono>
#include<cmath>
#include<cstdlib>
#include<cstdio>
#include <algorithm>



// 下りの遅延キューは GameStatePacket の大きさの枠に入れて運ぶ
static_assert(sizeof(HitResultPacket) <= sizeof(GameStatePacket), "HitResultPacket must fit DelayedPacket");
static_assert(sizeof(RoundEndPacket) <= sizeof(GameStatePacket), "RoundEndPacket must fit DelayedPacket");

/// @brief 包んで送る（S、通信の版5）。接続ごとの暗号化の状態は、GameServer が peer->data に付けている。
///        送った分は、その接続の席の通信量に数える（A1。暗号化の前の中身の大きさ）
void GameSession::SendTo(ENetPeer* peer, const void* data, size_t size, uint32_t flags)
{
    SecureChannel* ch = (SecureChannel*)peer->data;
    if (!ch) return;
    SecureSend(peer, *ch, data, size, flags);
    for (int i = 0; i < playerCount; ++i)
        if (peers[i] == peer) { CountTraffic(i, 1, data, size); break; }
}

/// @brief サーバーの単調時計の現在時刻(ms)。ラグ補償の基準時刻。
static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/// @brief 今の時刻（UNIX ミリ秒）。管理ページへの報告の時刻に使う
static int64_t UnixMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

GameSession::GameSession(GameMode m, ENetPeer* const ps[MAX_PLAYERS])
    : mode(m), playerCount(RuleOf(m).players), rules(MakeRules(m))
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

void GameSession::Start()
{
    startedUnixMs = UnixMs();   // 管理ページの試合の始まり（M3）
    for (int i = 0; i < playerCount; ++i) CountJoin(i);   // 全員の握手と JoinSession（A1）
    // このモードを遊べるマップから選ぶ（step2c）。パターン0(Open)は遮蔽が無く検証専用なので、
    // 通常の試合では選ばない。候補が無いときは Open にして、剰余のゼロ除算も塞いでおく
    uint8_t choices[256];
    int playable = 0;
    for (uint8_t id = PATTERN_FIRST_PLAYABLE; id < MapPatternCount(); ++id)
        if (MapSupports(id, mode)) choices[playable++] = id;
    activePattern = (playable > 0) ? choices[rand() % playable] : PATTERN_OPEN;
    // 開発用：--map=N で固定されていればそれを使う（--allow-dev のときだけ設定される）。
    // そのモードを遊べないマップなら使わない（出現地点が決まっていない）
    if (forcedPattern >= 0 && MapSupports((uint8_t)forcedPattern, mode)) activePattern = (uint8_t)forcedPattern;
    ApplyMapPattern(activePattern);
    OpenReplay();   // リプレイを書き始める（R1）。マップと名前より先に
    stats.Start(playerCount, team);   // 成績を数え始める（B2d-1）。ResetRound の前に
    ResetRound();
    // MapData を GameStart より先に送る。クライアントは GameStart を受け取ったときに、
    // MapData に載った出現地点へ自分を置く（step4）。同じ信頼の通り道なので順番は保たれる
    BroadcastMapData();

    for (uint8_t i = 0; i < playerCount; i++)
    {
        GameStartPacket pkt{};
        pkt.playerID = i;
        pkt.mode = mode;
        pkt.graceMs = GraceMsForClient();
        SendTo(peers[i], &pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
        SendNames(peers[i]);   // 席ごとの表示名（B2c）。GameStart の後に届く
        std::cout << "[GameSession] GameStart 送信 playerID=" << (int)i << "\n";
    }
}

void GameSession::Update(ENetHost* host)
{
    if (finished) return;
    ApplyKicks();   // 外す線を越えた人を外す（M4e）。それで試合が決着することもある
    if (finished) return;

    double now = NowMs();
    if (lastUpdateMs == 0.0) lastUpdateMs = now;
    simAccumMs += now - lastUpdateMs;
    lastUpdateMs = now;
    if (simAccumMs > 250.0) simAccumMs = 250.0;   // 止まった後は上限で切る

    // 下りの遅延キューは毎 tick 送り出す。以前は BroadcastGameState の中でしか
    // 送っていなかったので、インターバル中は止まっていた。ヒット結果とラウンド終了も
    // このキューを通るようになったので、止めるとキルの通知が届かなくなる
    FlushDown(NowMs());
    while (simAccumMs >= TICK_MS)
    {
        simAccumMs -= TICK_MS;

        // 切断で試合を止めるかはルールが決める（1対1 で誰か落ちた、2対2 で片方のチームが全員いない）
        const bool paused = rules->ShouldPause(*this);

        // チートの検知（M4）：合間と止めている間は、時間の改造を見る時計も止める（人のクライアントはその間 tick を進めない）
        const bool hold = paused || rules->InInterval();
        if (hold != speedHold)
        {
            speedHold = hold;
            for (int i = 0; i < playerCount; ++i) detect[i].speed.Hold(hold, now);
        }

        // ラウンドの合間。数えるのも、明けたら次のラウンドを始めるのもルールの仕事
        if (rules->InInterval())
        {
            rules->TickInterval(*this);
            continue;
        }
        // 止めている間はシムを止め、猶予を減らしながら、いる人へ状況を送る。
        // 動かし続けると落ちた側が lastInput の使い回しで滑り、
        // 残った側は無抵抗の的を撃ててしまう。
        if (paused)
        {
            --graceTicks;
            // 予算も同時に減らす。復帰で余った分は予算に残るので、
            // 「実際に試合を止めた合計時間」で上限が掛かる。
            // 減らすのは待たされている人がいる間だけ（全員いない間は、誰も待たされていない）
            if (graceBudgetTicks > 0 && AnyonePresent()) --graceBudgetTicks;

            if (graceTicks <= 0)
            {
                // 猶予が切れた。誰の勝ちにするかはルールが決め、試合を閉じる
                endHint = END_GRACE;   // 管理ページの要約に残す終わり方（M3）
                rules->OnGraceExpired(*this);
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
                    SendTo(peers[i], &sp, sizeof(sp), ENET_PACKET_FLAG_RELIABLE);
                }
            }
            continue;
        }

        // 止めていないときに、いない人はそのラウンドは倒れた扱い（step2c）。
        // 1対1 は落ちたら必ず止まるので、ここで倒れる人はいない
        if (DownAbsentPlayers())
        {
            if (finished) return;
            if (rules->InInterval()) continue;   // それでラウンドが終わった
        }

        // ラウンドの時計（ルール）。合間と切断の猶予の間は上で continue しているので、
        // 「シムが実際に進んだ tick」だけが減る。時間切れでラウンドを終えたら false
        if (!rules->TickRound(*this))
        {
            // ラウンドの終わりは、試合の終わり（finished）か合間のどちらかを必ず立てる。
            // finished のときに抜けないと、時計が負のまま再入して二重に終わらせる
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
    CountTraffic(senderID, 0, packet->data, packet->dataLength);   // 届いた分（A1。ほどいた後の中身の大きさ）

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
        // ほかの人の設定は消さない。4人それぞれ違う回線を作れるようにするため（step6。
        // 2人用のころは、非対称を作るためにほかの人を消していた）
        return;
    }

    if (type == PacketType::MapSelect && packet->dataLength >= sizeof(MapSelectPacket)) {
        // 開発用。開けたままだと改造クライアントが試合中に Open へ切り替えて
        // 相手の遮蔽物を消せてしまう
        if (!allowDevPackets) return;

        MapSelectPacket pkt{}; std::memcpy(&pkt, packet->data, sizeof(pkt));
        if (!MapSupports(pkt.patternID, mode)) return;   // このモードの出現地点が無いマップ（step2c）
        ApplyMapPattern(pkt.patternID);
        BroadcastMapData();
        return;
    }

    // 自分で抜ける（版7）。合間でも止めている間でも受ける
    if (type == PacketType::LeaveMatch && packet->dataLength >= sizeof(LeaveMatchPacket))
    {
        LeaveMatchPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));
        Leave(senderID, pkt.reason);
        return;
    }

    // クライアントの回線の数字（版6）。合間と猶予の間も受ける（管理ページの数字が途切れないように）
    if (type == PacketType::ClientStats && packet->dataLength >= sizeof(ClientStatsPacket))
    {
        const double now = NowMs();
        if (clientStatsAtMs[senderID] != 0.0 && now - clientStatsAtMs[senderID] < CLIENT_STATS_MIN_GAP_MS) return;
        ClientStatsPacket pkt{};
        std::memcpy(&pkt, packet->data, sizeof(pkt));
        clientStats[senderID] = UnpackClientStats(pkt);
        clientStatsAtMs[senderID] = now;
        return;
    }

    if (rules->InInterval()) return; // NetSim と ClientStats 以外はインターバル中無視

    // 試合を止めている間はシムが止まっているので溜めても消費されない。
    // 溜め続けると復帰後に猶予の長さぶんだけ入力が遅れて適用される
    if (rules->ShouldPause(*this)) return;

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
    // インターバル中や、試合を止めている間に解放された入力は OnReceive と同じく捨てる
    if (rules->InInterval() || rules->ShouldPause(*this)) return;

    // ここを通った時点を「届いた」とみなす。lastRecvTick も arrivalTick も
    // ここで記録されるので、模擬した上り遅延は queueWait に紛れ込まず
    // （巻き戻しでは RewindRttMs で1回だけ数える）、追い越しの判定も
    // 遅れて届いた現実どおりの状態を見る

    // --- チートの検知（M4）。ほどけた入力の中身だけで決める（送り元を偽ったパケットはここまで来ない）---
    if (detectMode != Detect::Mode::Off)
    {
        // 段1：ありえない値（上下の向き・使っていないボタン・バッファの申告）
        const uint32_t found = Detect::CheckInput(pkt, MAX_VIEW_BUFFER_TICKS);
        if (found != 0)
        {
            char b[96];
            std::snprintf(b, sizeof(b), "tick=%u pitch=%d/%d/%d buttons=0x%02X/0x%02X/0x%02X buffer=%u",
                pkt.tick, (int)(int16_t)pkt.pitch[0], (int)(int16_t)pkt.pitch[1], (int)(int16_t)pkt.pitch[2],
                (unsigned)pkt.buttons[0], (unsigned)pkt.buttons[1], (unsigned)pkt.buttons[2], (unsigned)pkt.bufferTicks);
            for (Detect::Kind k : { Detect::Kind::Pitch, Detect::Kind::Buttons, Detect::Kind::Buffer })
                if (Detect::Has(found, k)) NoteDetect(senderID, k, b);
        }
        // 段2：時間の改造。入力の tick がサーバーの時計より速く進む窓が続くか
        Detect::Seat& d = detect[senderID];
        double ratio = 0.0;
        if (d.speed.Feed(pkt.tick, NowMs(), ratio))
        {
            d.speedLastRatio = ratio;
            if (ratio > d.speedMaxRatio) d.speedMaxRatio = ratio;
            if (ratio > Detect::SPEED_RATIO_LIMIT)
            {
                ++d.speedStrikes;
                char b[48];
                std::snprintf(b, sizeof(b), "ratio=%.3f strikes=%u", ratio, d.speedStrikes);
                NoteDetect(senderID, Detect::Kind::Speed, b);
            }
            else d.speedStrikes = 0;
        }
    }

    // クライアント申告値なので上限を設ける（大きく申告するほど過去へ巻き戻せて有利になるため）
    // 上限はクライアントの補間のバッファの上限と同じ（E part 2。以前は 20 tick）
    bufferTicks[senderID] = (pkt.bufferTicks > MAX_VIEW_BUFFER_TICKS)
        ? (uint16_t)MAX_VIEW_BUFFER_TICKS : pkt.bufferTicks;
    if (pkt.tick > lastRecvTick[senderID]) lastRecvTick[senderID] = pkt.tick;
    CountOutgoingLoss(senderID, pkt.tick);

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

void GameSession::CountOutgoingLoss(int i, uint32_t tick)
{
    // 届いた tick の飛びが、途中で抜けたパケットの数（入力は重ねて送るので、中身は次で補われている）。
    // ここは上りの NetSim を通った後なので、模擬のロスも抜けとして数えられる
    uint32_t& last = outLastTick[i];
    if (last != 0 && tick > last && tick - last <= OUT_LOSS_RESET_TICKS)
    {
        outLost[i] += (int)(tick - last - 1);
        outRecv[i]++;
        last = tick;
    }
    else if (last != 0 && tick <= last && last - tick <= OUT_LOSS_RESET_TICKS)
    {
        return;   // 遅れて届いた古いもの。抜けとして数えた後なので、数え直さない
    }
    else
    {
        // 初めて、または大きく飛んだ・戻った（ラウンドの開始・クライアントの起動し直し）。
        // 抜けとは数えず、ここから数え直す
        outRecv[i]++;
        last = tick;
    }
    if (outRecv[i] + outLost[i] >= OUT_LOSS_WINDOW)
    {
        outLossPct[i] = (uint8_t)(outLost[i] * 100 / (outRecv[i] + outLost[i]));
        outRecv[i] = 0;
        outLost[i] = 0;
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

    // 管理ページ：切れた回数と時刻（戻るまでの長さを出す。M3）
    ++drops[slot];
    dropAtMs[slot] = NowMs();
    NoteGone(slot);   // 成績：切れたときの得点（B2d-1）

    // ほかの人へ知らせる（キルログに「P2 の接続が切れました」。止めないモードでは、これが無いと毎ラウンド倒れているようにしか見えない）
    SendPlayerConn(slot, PCONN_DROPPED);

    if (!rules->ShouldPause(*this))
    {
        // 止めずに続ける（2対2の1人・4人戦）。この人は次の tick に倒れた扱いになる。
        // 席は試合の終わりまで空けておく（版7。前は 45秒で外していた）
        std::cout << "[GameSession] player" << slot << " disconnected. playing on, seat kept until the match ends\n";
        AddConnEvent(slot, CONN_DROP, CONN_UNTIL_END, 0);
        return;
    }

    // 止める（1対1 で誰か落ちた、2対2 で片方のチームが全員いない）。猶予は試合全体の
    // 予算から切り出す。最初に止めたときに開始し、もう1人落ちても延長しない。
    // 予算が尽きていれば 0 のままなので、次の tick で試合が畳まれる
    if (graceTicks <= 0)
    {
        graceTicks = (graceBudgetTicks < graceTicksSetting)
            ? graceBudgetTicks : graceTicksSetting;
    }
    // 2対2・4人戦で全員いなくなった（展示の PC で回線が落ちて、同じ PC のボットも一緒に切れたときなど）。
    // 待たされている人はいないので、長く待つ（ふだんの猶予の4倍＝3分）。予算には縛られない
    if (KeepsSeatUntilEnd(mode) && !AnyonePresent())
    {
        const int allGone = graceTicksSetting * ALL_GONE_GRACE_MULT;
        if (graceTicks < allGone) graceTicks = allGone;
    }

    std::cout << "[GameSession] player" << slot
        << " disconnected. grace " << (graceTicks * 1000 / 60)
        << "ms (budget " << (graceBudgetTicks * 1000 / 60) << "ms)\n";
    AddConnEvent(slot, CONN_DROP, CONN_PAUSED, (uint32_t)(graceTicks > 0 ? graceTicks * 1000 / 60 : 0));
}

void GameSession::Leave(int slot, uint8_t reason)
{
    if (finished || slot < 0 || slot >= playerCount) return;
    if (left[slot] || out[slot]) return;   // もう抜けている・外れている
    left[slot] = true;

    // つながったまま抜けた（メニュー）なら、ここから切断中と同じ扱い（毎ラウンド倒れる）。
    // この接続から届くものは、もうこの席として扱わない。先に積んだものが届いてから切る
    if (!dropped[slot])
    {
        dropped[slot] = true;
        dropAtMs[slot] = NowMs();
        NoteGone(slot);   // 成績：抜けたときの得点（B2d-1）。切れた後に「戻らない」を選んだなら、切れたときの分のまま
        peerIds[slot] = 0;
        if (peers[slot] && peers[slot]->state == ENET_PEER_STATE_CONNECTED) enet_peer_disconnect_later(peers[slot], 0);
    }
    std::cout << "[GameSession] player" << slot << " left the match (reason " << (int)reason << "). playing on\n";
    AddConnEvent(slot, CONN_OUT, CONN_LEFT, 0);
    SendPlayerConn(slot, PCONN_LEFT);   // ほかの人へ（キルログに「P2 が試合から抜けました」）

    // 試合を止めていたなら、抜けたことで止める理由（戻ってくるかもしれない人）が無くなったかもしれない。
    // 無くなったら猶予を解いて再開する（Reconnect と同じく、止めていた間の入力は組み直す）
    if (graceTicks > 0 && !rules->ShouldPause(*this))
    {
        graceTicks = 0;
        PeerStatusPacket sp{};
        sp.disconnected = 0;
        sp.graceRemainMs = 0;
        for (int i = 0; i < playerCount; ++i)
        {
            RestartInputs(i);
            if (!dropped[i]) SendTo(peers[i], &sp, sizeof(sp), ENET_PACKET_FLAG_RELIABLE);
        }
    }

    // つながっている人も、戻ってくるかもしれない人もいなければ、続けても意味が無い。結果を出さずに閉じる。
    // ほかの人が残っていれば、決着がつくまで続ける（抜けた席は毎ラウンド倒れるので、残った側がラウンドを取る）
    for (int i = 0; i < playerCount; ++i)
        if (!dropped[i] || (!left[i] && !out[i])) return;
    std::cout << "[GameSession] everyone has left\n";
    CloseMatch();
}

void GameSession::RestartInputs(int i)
{
    inputQueue[i].clear();
    inDelayQueue[i].clear();   // 模擬回線（上り）で止めていた分も古い番号なので捨てる
    simStarted[i] = false;
    tickBudget[i] = BURST_MAX;
    queueWait[i] = 0;
    starveRun[i] = 0;
}

void GameSession::SendNames(ENetPeer* peer)
{
    PlayerNamesPacket pn{};
    std::memcpy(pn.names, names, sizeof(pn.names));
    SendTo(peer, &pn, sizeof(pn), ENET_PACKET_FLAG_RELIABLE);
}

void GameSession::SendPlayerConn(int slot, uint8_t state)
{
    PlayerConnPacket pc{};
    pc.slot = (uint8_t)slot;
    pc.state = state;
    ReplayPacket(&pc, sizeof(pc));   // リプレイ（R1）
    // 本人と、いない人には送らない（戻った人には Reconnect でまとめて送る）
    for (int i = 0; i < playerCount; ++i)
    {
        if (i == slot || dropped[i]) continue;
        SendTo(peers[i], &pc, sizeof(pc), ENET_PACKET_FLAG_RELIABLE);
    }
}

void GameSession::ApplyKicks()
{
    bool anyOut = false, anyImpossible = false;
    for (int i = 0; i < playerCount; ++i)
    {
        if (!kickPending[i]) continue;
        kickPending[i] = false;
        if (out[i]) continue;   // もう外れている
        if (kickReason[i] == KICK_INVALID_INPUT) anyImpossible = true;
        NoteGone(i);   // 成績：外れたときの得点（B2d-1）
        // 理由を伝えてから切る（信頼する送り方。disconnect_later なので、Kicked が届いてから切れる）
        if (!dropped[i] && peers[i])
        {
            KickedPacket kp{};
            kp.reason = kickReason[i];
            SendTo(peers[i], &kp, sizeof(kp), ENET_PACKET_FLAG_RELIABLE);
            enet_peer_disconnect_later(peers[i], 0);
        }
        // 猶予切れと同じく試合から外す。JoinSession は IsSlotOut で断るので、A2 でも戻れない。
        // この接続から届くものはもうこの席として扱わず、後で届く切断の知らせも dropped なので数えない
        dropped[i] = true;
        out[i] = true;
        kicked[i] = true;
        peerIds[i] = 0;
        players[i].alive = false;
        players[i].hp = 0;
        anyOut = true;
        std::cout << "[Detect] p" << i << " を試合から外しました（理由 " << (int)kickReason[i] << "）\n";
        AddConnEvent(i, CONN_OUT, CONN_KICKED, 0);
        if (replay.IsOpen())
        {
            Replay::KickRec k{};
            k.at = ReplayNow();
            k.seat = (uint8_t)i;
            k.reason = kickReason[i];
            replay.Kick(k);   // リプレイ（R1）
        }
        SendPlayerConn(i, PCONN_KICKED);   // ほかの人へ（キルログに「P2 が試合から外されました」）
    }
    // ありえない入力（段1）で外したら、試合ごと終える。勝ちも負けもない（VALORANT と同じ考え方、B2d-1）。
    // 外した人とほかの人の結果の扱いは、ランクサーバーが要約の終わり方（END_VOID）を見て決める
    if (anyImpossible)
    {
        std::cout << "[Detect] ありえない入力で外したので、試合を終えます\n";
        endHint = END_VOID;
        GameEndPacket gp{};
        gp.winnerTeam = MATCH_VOID;
        FinishMatch(gp);
        return;
    }
    // 疑わしい操作（段2）なら、残りで続けるか、決着させるかはルールが決める（猶予切れと同じ）
    if (anyOut)
    {
        endHint = END_OUT;
        rules->OnPlayerOut(*this);
        if (!finished) endHint = END_SCORE;
    }
}

void GameSession::NoteGone(int slot)
{
    ResumeSessionPacket rp{};
    rules->FillResume(rp);
    int lead = 0;
    for (int t = 0; t < MAX_TEAMS; ++t)
        if (rp.teamRounds[t] > lead) lead = rp.teamRounds[t];
    stats.Gone(slot, lead, rules->RoundsPlayed());
}

void GameSession::RoundEnded()
{
    // ラウンドの終わりに試合にいた人（切れていない。抜けた・外れた人も dropped）と、生き残っていた人
    bool present[MAX_PLAYERS] = {}, alive[MAX_PLAYERS] = {};
    for (int i = 0; i < playerCount; ++i)
    {
        present[i] = !dropped[i];
        alive[i] = players[i].alive;
    }
    stats.RoundEnd(present, alive);
}

void GameSession::OpenReplay()
{
    if (replayDir.empty()) return;   // --replay=off
    replayStartMs = NowMs();
    if (!replay.Open(replayDir, sessionId, replayPort, PROTOCOL_VERSION, Replay::MIN_FREE_BYTES)) return;   // 空きが少なければ書かない（RS-3b）
    Replay::Info info{};
    info.sessionId = sessionId;
    info.port = replayPort;
    info.mode = (uint8_t)mode;
    info.seats = (uint8_t)playerCount;
    info.startUnixMs = startedUnixMs;
    for (int i = 0; i < playerCount; ++i) info.team[i] = team[i];
    info.mapPattern = activePattern;
    info.detectMode = (uint8_t)detectMode;
    replay.Info(info);
    // 席ごとの表示名（ゲストは空。B2c）
    PlayerNamesPacket pn{};
    std::memcpy(pn.names, names, sizeof(pn.names));
    ReplayPacket(&pn, sizeof(pn));
}

Replay::Stamp GameSession::ReplayNow() const
{
    Replay::Stamp at{};
    const double ms = NowMs() - replayStartMs;
    at.ms = ms > 0.0 ? (uint32_t)ms : 0;
    at.tick = serverSimTick;
    return at;
}

void GameSession::ReplayPacket(const void* data, size_t size)
{
    if (replay.IsOpen()) replay.Packet(ReplayNow(), data, size);
}

void GameSession::RecordTick(const GameStatePacket& s)
{
    if (!replay.IsOpen()) return;
    Replay::TickHead head{};
    head.at = ReplayNow();
    head.at.tick = s.serverTick;
    head.roundRemainTicks = s.roundRemainTicks;
    head.seats = (uint8_t)playerCount;
    Replay::SeatTick seats[MAX_PLAYERS] = {};
    for (int i = 0; i < playerCount; ++i)
    {
        Replay::SeatTick& t = seats[i];
        t.view = s.players[i];
        t.buttons = lastInput[i].buttons;
        t.ammo = (uint8_t)std::clamp(weapon[i].ammo, 0, 255);
        t.flags = (uint8_t)((dropped[i] ? Replay::SEAT_GONE : 0) |
            (weapon[i].reloadEndTick > serverSimTick ? Replay::SEAT_RELOADING : 0));
        // 画面に出していた tick の申告が、この tick からどれだけ前か。再生で「その人に見えていたもの」を描く
        if (viewTick[i] == 0) t.viewBack = Replay::NO_VIEW;
        else
        {
            const int64_t back = (int64_t)s.serverTick * VIEW_TICK_ONE - (int64_t)viewTick[i];
            t.viewBack = (uint16_t)std::clamp<int64_t>(back, 0, Replay::NO_VIEW - 1);
        }
    }
    replay.Tick(head, seats);
}

void GameSession::CloseReplay()
{
    if (!replay.IsOpen()) return;
    Replay::EndRec end{};
    end.at = ReplayNow();
    end.winnerTeam = winnerTeam;
    end.endReason = endReason;
    if (replay.Close(end))
        std::cout << "[Replay] 書きました: " << replay.Path() << "（" << replay.Bytes() << " バイト）\n";
}

bool GameSession::DownAbsentPlayers()
{
    bool any = false;
    for (int i = 0; i < playerCount; ++i)
    {
        if (!dropped[i] || !players[i].alive) continue;
        // HP も 0 にする。GameState を見る人（ボット・クライアント）にも倒れていると分かる
        players[i].alive = false;
        players[i].hp = 0;
        any = true;
    }
    // ラウンドを終えるかどうかはルールが決める（撃たれて倒れたときと同じ）
    if (any) rules->OnKilled(*this);
    return any;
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
    // 戻る前に、試合を止めていたか（止めていたなら、ほかの人の tick も進んでいない）
    const bool wasPaused = rules->ShouldPause(*this);
    // 切れていたか（Alt+F4 ですぐ戻ると、サーバーが切断に気づく前に戻ってくる。管理ページ用、M3）
    const bool wasDropped = dropped[slot];
    // 切れていた長さ。気づく前に戻ったときは、古い接続から最後に何か届いてからの長さにする
    // （Alt+F4 では接続が黙って消えるので、ENet が切断に気づくまで約10秒かかる）
    uint32_t awayMs = 0;
    uint8_t  backFlags = 0;
    if (wasDropped)
    {
        awayMs = (uint32_t)(NowMs() - dropAtMs[slot]);
    }
    else if (peers[slot])
    {
        const enet_uint32 nowEnet = enet_time_get();
        const enet_uint32 last = peers[slot]->lastReceiveTime;
        awayMs = (nowEnet >= last) ? nowEnet - last : 0;
        backFlags = CONN_QUICK;
    }

    peers[slot] = newPeer;
    peerIds[slot] = newPeer->connectID;
    dropped[slot] = false;
    CountJoin(slot);   // 新しい接続の握手と JoinSession（A1）

    // 止めるほどの切断が無くなったら、猶予を解除して再開。まだ止めるなら計時を続ける
    const bool paused = rules->ShouldPause(*this);
    if (!paused) graceTicks = 0;
    // 全員いなかった間の長い猶予（3分）のまま、戻った人を待たせない。誰かが戻ったら、ふだんの猶予に戻す
    else if (graceTicks > graceTicksSetting && AnyonePresent())
        graceTicks = (graceBudgetTicks < graceTicksSetting) ? graceBudgetTicks : graceTicksSetting;

    // 復帰した側は tick を権威状態に貼り替えるので、サーバーも
    // このスロットの入力を次に届いたものから組み直す。
    // 止めていたなら、ほかの人も猶予のあいだ tick が進んでいないので同じ扱いにする。
    // ここを復帰した側だけにすると、残った側の入力が猶予の長さぶん遅れ続ける。
    // 止めていなければ（2対2の1人・4人戦）、ほかの人は進み続けていたので触らない
    for (int i = 0; i < playerCount; ++i)
        if (wasPaused || i == slot) RestartInputs(i);

    // 本人へ: playerID とラウンド数。GameStart と違いスポーンへは戻さない
    ResumeSessionPacket rp{};
    rp.playerID = (uint8_t)slot;
    rp.mode = mode;
    rules->FillResume(rp);
    rp.graceMs = GraceMsForClient();
    SendTo(newPeer, &rp, sizeof(rp), ENET_PACKET_FLAG_RELIABLE);
    SendNames(newPeer);   // 席ごとの表示名（B2c）。起動し直して戻ったクライアントは持っていない

    // 戻った本人へ、今いない人を知らせる（いない間の知らせは届いていない）。ResumeSession の後に届く
    for (int i = 0; i < playerCount; ++i)
    {
        if (i == slot || !dropped[i]) continue;
        PlayerConnPacket pc{};
        pc.slot = (uint8_t)i;
        pc.state = kicked[i] ? PCONN_KICKED : left[i] ? PCONN_LEFT : PCONN_DROPPED;
        SendTo(newPeer, &pc, sizeof(pc), ENET_PACKET_FLAG_RELIABLE);
    }
    // ほかの人へ「P2 が戻りました」。サーバーが切断に気づく前に戻ったときは、切れた知らせも出していないので送らない
    if (wasDropped) SendPlayerConn(slot, PCONN_BACK);

    // 止めていたのが解けたら、ほかの全員へ再開を知らせる。
    // まだ止めるなら、切断中の表示を出したままにする
    if (wasPaused && !paused)
    {
        PeerStatusPacket sp{};
        sp.disconnected = 0;
        sp.graceRemainMs = 0;
        for (int i = 0; i < playerCount; ++i)
        {
            if (i == slot || dropped[i]) continue;
            SendTo(peers[i], &sp, sizeof(sp), ENET_PACKET_FLAG_RELIABLE);
        }
    }

    // 障害物を失っているので配り直す
    BroadcastMapData();

    std::cout << "[GameSession] player" << slot << " reconnected\n";
    ++reconnects[slot];
    AddConnEvent(slot, CONN_BACK, backFlags, awayMs);
}

void GameSession::BroadcastGameState(ENetHost* host)
{
    double now = NowMs();

    // --- 全員に同じ部分：全員の見た目・ラウンドの残り ---
    GameStatePacket shared{};
    // この位置が何 tick 目のものか。履歴（SaveHistoryTick）と同じ番号なので、
    // クライアントが「見ていた tick」を申告すれば、同じ位置へ巻き戻せる
    shared.serverTick = serverSimTick;
    shared.roundRemainTicks = rules->RoundRemainTicks();
    shared.playerCount = (uint8_t)playerCount;
    for (int p = 0; p < playerCount; ++p)
    {
        PlayerView& v = shared.players[p];
        v.x = players[p].x; v.y = players[p].y; v.z = players[p].z;
        v.yaw = (uint16_t)lastInput[p].yaw;
        v.pitch = (uint16_t)lastInput[p].pitch;
        v.hp = (uint8_t)(players[p].hp > 0 ? players[p].hp : 0);
        v.fired = firedFlag[p];
    }
    // 送るのは人数分だけ。1対1は 107B、4人は 143B
    const size_t wireSize = GameStateWireSize(playerCount);
    RecordTick(shared);   // リプレイ（R1）：全員に同じ部分と、サーバーだけが知る入力

    for (int i = 0; i < playerCount; ++i)
    {
        // 連番は捨てる前に進める。捨てた分が連番の抜けになり、クライアントの下りのロスに出る（H）
        const uint32_t seq = ++gameStateSeq[i];

        // Packet loss simulation (NetSim, down). GameState だけが対象。
        // ヒット結果などの信頼パケットは実際の回線でも再送されるので落とさない
        if (simDownLossPct[i] > 0.0f && (rand() % 100) < (int)simDownLossPct[i]) continue;

        GameStatePacket pkt = shared;

        // --- 受け取る人ごとの部分：連番、ATD の表示、上りのパケットのロス、本人の権威を持つ状態 ---
        pkt.seq = seq;
        pkt.outLossPct = outLossPct[i];
        // ATD は1人ずつ違う（step6）。欄の名前は2人用のころのまま：
        // atdDeltaMs＝その人への遅延、atdInteracting＝誰かと交戦中、atdFasterID＝合わせている相手の席（255 は無し）
        pkt.atdDeltaMs = (uint32_t)atdDelayMs[i];
        pkt.atdInteracting = 0;
        for (int j = 0; j < playerCount; ++j)
            if (j != i && Engaged(i, j)) pkt.atdInteracting = 1;
        pkt.atdFasterID = (atdMatchTo[i] >= 0) ? (uint8_t)atdMatchTo[i] : (uint8_t)255;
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
        pkt.auth.wRecoil = weapon[i].recoil;

        // ATD と NetSim の下り遅延は QueueDown の中で掛かる
        QueueDown(i, &pkt, wireSize, ENET_PACKET_FLAG_UNSEQUENCED, now);
    }

    // 全員分のパケットを作り終えてからクリアする
    for (int i = 0; i < playerCount; ++i) firedFlag[i] = 0;
}

void GameSession::QueueDown(int i, const void* data, size_t size, uint32_t flags, double nowMs)
{
    DelayedPacket dp{};
    if (size > sizeof(dp.data)) return;   // 枠に収まらない物は通さない（上の static_assert で防いでいる）
    std::memcpy(dp.data, data, size);
    dp.size = (uint16_t)size;
    dp.flags = flags;

    // 遅延 = その人への ATD + 模擬の下りの遅延 + 模擬の下りの揺れ。
    // 先入れ先出しで送るので、ここで引いた値が前のパケットより短くても追い越さない
    double jit = (simDownJitterMs[i] > 0.0f) ? (rand() % ((int)simDownJitterMs[i] + 1)) : 0.0;
    dp.sendAtMs = nowMs + atdDelayMs[i] + simDownLatencyMs[i] + jit;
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
            // 包むのは送る直前。番号が実際に送る順になる
            const DelayedPacket& dp = dq.front();
            SendTo(peers[i], dp.data, dp.size, dp.flags);
            dq.pop_front();
        }
    }
}

void GameSession::UpdateAdaptiveTimeDelay()
{
    const double tickMs = 1000.0 / 60.0;

    // --- 交戦：敵どうしの2人1組ごとに、残り時間を数える（step6）---
    // 見えている間は ENGAGE_HOLD_MS に保ち、見えなくなったら減らしていく。
    // 弾が当たったときは HoldEngageOnHit がもっと長く延ばしている
    for (int a = 0; a < playerCount; ++a)
    {
        for (int b = a + 1; b < playerCount; ++b)
        {
            double& t = engageMs[a][b];
            // 味方どうし、倒れている人、落ちている人とは交戦しない
            const bool canFight = team[a] != team[b] && players[a].alive && players[b].alive
                && !dropped[a] && !dropped[b];
            if (!canFight) t = 0.0;
            else if (Sees(a, b)) { if (t < ENGAGE_HOLD_MS) t = ENGAGE_HOLD_MS; }
            else { t -= tickMs; if (t < 0.0) t = 0.0; }
            engageMs[b][a] = t;
        }
    }

    // --- 1人ずつ：交戦している敵のうち、自分より遅い人との差の最大だけ遅らせる ---
    const double rampStep = tickMs * (ATD_MAX_MS / ATD_RAMP_MS);
    for (int i = 0; i < playerCount; ++i)
    {
        double target = 0.0;
        atdMatchTo[i] = -1;
        if (atdEnabled)
        {
            for (int j = 0; j < playerCount; ++j)
            {
                if (j == i || !Engaged(i, j)) continue;
                const double d = DownLatencyMs(j) - DownLatencyMs(i);   // 下りの片道の差
                if (d > target) { target = d; atdMatchTo[i] = j; }
            }
            if (target > ATD_MAX_MS) target = ATD_MAX_MS;
        }

        // 急に変えると画面が止まって見えるので、少しずつ近づける
        double diff = target - atdDelayMs[i];
        if (diff > rampStep) diff = rampStep;
        if (diff < -rampStep) diff = -rampStep;
        atdDelayMs[i] += diff;
        if (atdDelayMs[i] < 0.0) atdDelayMs[i] = 0.0;
    }

    CountAtdStats();   // 計測（step6b）
}

void GameSession::CountAtdStats()
{
    ++statTicks;
    for (int i = 0; i < playerCount; ++i)
    {
        if (dropped[i] || !peers[i]) continue;
        statDownSum[i] += DownLatencyMs(i);
        bool engaged = false;
        for (int j = 0; j < playerCount; ++j)
            if (j != i && Engaged(i, j)) engaged = true;
        if (engaged)
        {
            ++statEngagedTicks[i];
            statDelaySum[i] += atdDelayMs[i];
        }
    }
    // 交戦中の2人ごとに、ATD の前と後の遅延の差を数える。後の方が小さいほど、条件がそろっている
    for (int a = 0; a < playerCount; ++a)
    {
        for (int b = a + 1; b < playerCount; ++b)
        {
            if (!Engaged(a, b)) continue;
            const double da = DownLatencyMs(a), db = DownLatencyMs(b);
            ++statPairTicks[a][b];
            statRawDiffSum[a][b] += std::fabs(da - db);
            statEffDiffSum[a][b] += std::fabs((da + atdDelayMs[a]) - (db + atdDelayMs[b]));
        }
    }
}

void GameSession::PrintAtdStats() const
{
    // 1行目：ATD が掛かっていたか。2行目から：1人ずつ、2人1組ずつ。
    // 計測の台本（ボットの回線を変えて何試合も流す）が、この行を集めて足し合わせる
    std::cout << "[ATDSTAT] atd=" << (atdEnabled ? "on" : "off") << " mode=" << (int)mode
        << " ticks=" << statTicks << "\n";
    for (int i = 0; i < playerCount; ++i)
    {
        const double down = statTicks ? statDownSum[i] / statTicks : 0.0;
        const double delay = statEngagedTicks[i] ? statDelaySum[i] / statEngagedTicks[i] : 0.0;
        std::cout << "[ATDSTAT] p" << i << " down=" << (int)std::round(down)
            << " engagedTicks=" << statEngagedTicks[i] << " atdAvg=" << (int)std::round(delay)
            << " kills=" << statKills[i] << " deaths=" << statDeaths[i] << "\n";
    }
    for (int a = 0; a < playerCount; ++a)
    {
        for (int b = a + 1; b < playerCount; ++b)
        {
            const uint32_t n = statPairTicks[a][b];
            if (n == 0) continue;
            std::cout << "[ATDSTAT] pair p" << a << "-p" << b << " ticks=" << n
                << " rawDiff=" << std::round(statRawDiffSum[a][b] / n * 10.0) / 10.0
                << " effDiff=" << std::round(statEffDiffSum[a][b] / n * 10.0) / 10.0 << "\n";
        }
    }
}

void GameSession::NoteDetect(int slot, Detect::Kind kind, const std::string& detail)
{
    if (detectMode == Detect::Mode::Off) return;
    const int i = SafeSlot(slot);
    Detect::Seat& d = detect[i];
    const uint32_t n = ++d.counts[(int)kind];
    // ずっと続く人がいてもログを埋めないよう、種類ごとに最初の数回だけ1行ずつ出す（残りは試合の終わりにまとめて）
    if (n <= Detect::LOG_FIRST)
        std::cout << "[Detect] p" << i << " " << Detect::Info(kind).name << " #" << n << " " << detail << "\n";
    // 外す線を越えたら1回だけ残す。enforce なら、次の Update の頭で外す（M4e。数えている途中で席を消さない）
    bool line = false;
    if (!d.overLine && Detect::CrossesLine(kind, d))
    {
        d.overLine = true;
        d.overLineKind = kind;
        line = true;
        const bool enforce = detectMode == Detect::Mode::Enforce;
        std::cout << "[Detect] p" << i << " 外す線を越えました（" << Detect::Info(kind).name
            << "、" << Detect::ModeName(detectMode) << (enforce ? "：外します）\n" : "：まだ外しません）\n");
        if (enforce)
        {
            kickPending[i] = true;
            kickReason[i] = Detect::Info(kind).stage == Detect::Stage::Impossible ? KICK_INVALID_INPUT : KICK_REPEATED;
        }
    }
    // 管理ページへ（ログに出すのと同じとき。M4b）。GameServer が毎ループ取り出して送る
    if (n <= Detect::LOG_FIRST || line)
    {
        AdminDetection e{};
        e.ts = UnixMs();
        e.sessionId = sessionId;
        e.seat = (uint8_t)i;
        e.kind = (uint8_t)kind;
        e.stage = (uint8_t)Detect::Info(kind).stage;
        e.flags = line ? (uint8_t)(DETECT_LINE | (kickPending[i] ? DETECT_KICKED : 0)) : (uint8_t)0;
        e.seatFlags = SeatFlags(i);
        e.mode = (uint8_t)detectMode;
        e.count = n;
        MatchReport::CopyName(e.detail, detail.c_str());
        detections.push_back(e);
        if (detections.size() > 64) detections.erase(detections.begin());   // 普通は毎ループ取り出されるので溜まらない
        if (replay.IsOpen())
        {
            Replay::DetectRec r{};
            r.at = ReplayNow();
            r.seat = e.seat;
            r.kind = e.kind;
            r.stage = e.stage;
            r.flags = e.flags;
            r.count = e.count;
            replay.Detect(r);   // リプレイ（R1）
        }
    }
}

void GameSession::PrintDetectStats() const
{
    // 1人1行。計測の台本（M4d）が、この行を集めて誤検知を数える
    if (detectMode == Detect::Mode::Off) return;
    for (int i = 0; i < playerCount; ++i)
    {
        const Detect::Seat& d = detect[i];
        std::cout << "[DETECTSTAT] p" << i;
        for (int k = 0; k < Detect::KIND_COUNT; ++k)
            std::cout << " " << Detect::Info((Detect::Kind)k).name << "=" << d.counts[k];
        std::cout << " speedMax=" << std::round(d.speedMaxRatio * 1000.0) / 1000.0
            << " oldViewMax=" << d.oldViewMax
            << " line=" << (d.overLine ? Detect::Info(d.overLineKind).name : "-") << "\n";
    }
}

bool GameSession::Sees(int a, int b) const
{
    // 目の高さで見る。胸の高さだと、上端が胸より高く目より低い障害物
    // （Ledge の台2など）で「撃ち合えるのに交戦と判定されない」場所ができる。
    // ATD が入らなければ速い側の有利がそのまま残るので、
    // 判定は「見えているか」に寄せて、入りそこねるより入りすぎる側に倒す
    const float eye = SimConst::EYE_HEIGHT.ToFloat();

    // 今の位置と、2人とも今の速さのまま先読みした位置の2通りで調べる。
    // 壁の角から出る直前に交戦に入れておけば、出た時点で遅延が掛かりきっている
    for (int k = 0; k < 2; ++k)
    {
        const float s = (k == 0) ? 0.0f : ENGAGE_LOOKAHEAD_S;
        const float ax = players[a].x + simState[a].vel.x.ToFloat() * s;
        const float ay = players[a].y + simState[a].vel.y.ToFloat() * s;
        const float az = players[a].z + simState[a].vel.z.ToFloat() * s;
        const float bx = players[b].x + simState[b].vel.x.ToFloat() * s;
        const float by = players[b].y + simState[b].vel.y.ToFloat() * s;
        const float bz = players[b].z + simState[b].vel.z.ToFloat() * s;

        // どちらかが相手を視野に入れていること。正面からの撃ち合いは必ず入り、
        // 背後から撃つ側（撃つ側だけが見ている）も入る
        if (!InView(a, ax, az, bx, bz) && !InView(b, bx, bz, ax, az)) continue;
        if (!RayBlocked(ax, ay + eye, az, bx, by + eye, bz)) return true;
    }
    return false;
}

bool GameSession::InView(int from, float fx, float fz, float tx, float tz) const
{
    // 向きは最後に使った入力の yaw（Angle16。0 が +Z、16384 が +X）。上下の向きは見ない
    const float yaw = (uint16_t)lastInput[from].yaw * (6.2831853f / 65536.0f);
    const float lx = std::sin(yaw), lz = std::cos(yaw);
    const float dx = tx - fx, dz = tz - fz;
    const float d = std::sqrt(dx * dx + dz * dz);
    if (d < 1e-3f) return true;   // 重なっている
    return (lx * dx + lz * dz) / d >= std::cos(ENGAGE_FOV_HALF_DEG * (3.14159265f / 180.0f));
}

void GameSession::HoldEngageOnHit(int shooter, int target)
{
    if (shooter == target) return;
    if (engageMs[shooter][target] < ENGAGE_HIT_HOLD_MS)
        engageMs[shooter][target] = engageMs[target][shooter] = ENGAGE_HIT_HOLD_MS;
}

/// @brief ATD 適用「前」の下り片道遅延。ATD 自身の制御入力なので、
///        ここに atdDelayMs を足してはいけない（自己参照で発振する）。
///        上りの模擬遅延も足さない。ATD は下りの遅延差で動く設計
///        （step6 で4人向けに作り直したときも、下りの差だけで合わせることにした）。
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
    // ATD は回線の速い人への配信を遅らせて体感差を均す。その遅延ぶんだけ
    // クライアントが見ている絵も過去になるので、巻き戻しに含める。
    return (double)peers[i]->roundTripTime
        + simDownLatencyMs[i] + simUpLatencyMs[i] + atdDelayMs[i];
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
    // 全席の出現地点。クライアントは自分の出現地点と向き、相手を置き直す場所に使う（step4）
    for (int i = 0; i < MAX_PLAYERS; ++i) pkt.spawns[i] = MapSpawn(activePattern, mode, i);
    ReplayPacket(&pkt, sizeof(pkt));   // リプレイ（R1）
    for (int i = 0; i < playerCount; ++i) {
        // 切断中の席へは送らない。ENet はピアの構造体を使い回すので、別の接続に届いてしまう
        if (!peers[i] || dropped[i]) continue;
        SendTo(peers[i], &pkt, sizeof(pkt), ENET_PACKET_FLAG_RELIABLE);
    }
}

bool GameSession::RayBlocked(float ox, float oy, float oz, float ex, float ey, float ez) const
{
    float dx = ex - ox, dy = ey - oy, dz = ez - oz;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-3f) return false;
    dx /= dist; dy /= dist; dz /= dist;
    for (const AABB& o : mapObstacles)
        if (o.Intersects(ox, oy, oz, dx, dy, dz, dist)) return true;
    return false;
}

ShotHit GameSession::FindShotTarget(const PendingShot& shot)
{
    const int shooter = shot.shooter;

    // 弾が当たりうる人。撃った本人・味方（同士討ちなし）・倒れている人は外し、弾がすり抜ける。
    // 生死は tick の始めのまま見る（この tick の弾で倒れた人が決まるのは、全部の弾を見てから）
    ShotTarget targets[MAX_PLAYERS];
    bool anyTarget = false;
    for (int t = 0; t < playerCount; ++t)
    {
        targets[t].canBeHit = (t != shooter) && players[t].alive && team[t] != team[shooter];
        if (targets[t].canBeHit) anyTarget = true;
    }
    // 撃てる相手が1人もいなければ何もしない（今までの「相手が倒れていたら何もしない」と同じ）
    if (!anyTarget) return ShotHit{};

    // 原点：撃った側の権威位置 + 目の高さ（詐称不可）。撃った瞬間の値を控えてある
    const ShotRay ray{ shot.eye.x.ToFloat(), shot.eye.y.ToFloat(), shot.eye.z.ToFloat(),
                       shot.dir.x.ToFloat(), shot.dir.y.ToFloat(), shot.dir.z.ToFloat() };

    // --- ラグ補償：相手を「撃った側が見ていた瞬間」へ巻き戻す ---
    // 以前は 補間遅れ + 往復遅延 + キュー待ち を足した推定値で巻き戻していた。
    // 項目ごとの端数が積み上がって 1〜2tick ずれるので、クライアントが
    // 「画面に出していた相手はサーバーの何 tick 目か」を申告する方式に替えた。
    // 推定値は、申告が無いとき（ボット）の代わりと、申告を信用する範囲の基準に使う
    const double nowT = (double)serverSimTick;
    const double baseBack = RewindRttMs(shooter) / TICK_MS + (double)shot.queueWait;
    const double estBack = baseBack + (double)bufferTicks[shooter];

    ViewStats& vs = viewStats[shooter];
    vs.shots++;

    double back = estBack;
    double declView = 0.0;   // 診断用：申告そのもの（切り詰め前）
    if (shot.viewTick != 0)
    {
        declView = (double)shot.viewTick / (double)VIEW_TICK_ONE;
        back = nowT - declView;
        vs.declared++;
        vs.sumDiff += back - estBack;
        vs.sumAbs += std::fabs(back - estBack);

        // 申告値なので、信用する範囲に収める（Fps/ShotJudge）
        bool clamped = false;
        RewindClamp side = RewindClamp::None;
        const double declaredBack = back;
        back = LimitDeclaredRewind(back, RewindRttMs(shooter) / TICK_MS, shot.queueWait, clamped, &side);
        if (clamped) vs.clamped++;

        // チートの検知（M4）：届くより新しい tick を見ていた（段1）、古い側へ大きく超えた申告が続く（段2）。
        // 少しだけ超えたものは数えない（回線の揺れとフレームの詰まりで、正直な人も少し超える。M4d の計測）。
        // 下りが止まって画面が止まっていた分も数えない（止まっている間の申告は正直に古くなる）
        const bool ahead = side == RewindClamp::TooNew && Detect::CountsAsViewAhead(declaredBack, back);
        const bool old = side == RewindClamp::TooOld && Detect::CountsAsOldView(declaredBack, back, shot.viewLag);
        if ((ahead || old) && detectMode != Detect::Mode::Off)
        {
            char b[80];
            std::snprintf(b, sizeof(b), "back=%.1f limit=%.1f lag=%.1f qw=%u", declaredBack, back, shot.viewLag, shot.queueWait);
            if (ahead) NoteDetect(shooter, Detect::Kind::ViewAhead, b);
            else
            {
                Detect::Seat& d = detect[shooter];
                d.oldViewInWindow = d.oldView.Hit(serverSimTick);
                if (d.oldViewInWindow > d.oldViewMax) d.oldViewMax = d.oldViewInWindow;
                NoteDetect(shooter, Detect::Kind::OldView, b);
            }
        }
    }

    // 履歴の範囲に収める。新しい端は 1tick 前（この tick の位置は TickSim の最後に保存する）
    if (back < 1.0) back = 1.0;
    if (back > (double)MAX_REWIND_TICKS) back = (double)MAX_REWIND_TICKS;
    ++rewindHist[shooter][MatchReport::RewindBucket(back)];   // 管理ページの「巻き戻しの量の分かれ方」（M3）
    double viewT = nowT - back;
    if (viewT < 0.0) viewT = 0.0;

    // 当たりうる人を、その瞬間の位置へ戻す。tick の途中は前後の履歴を補間する
    // （クライアントの描画と同じ線形補間）
    const uint32_t t0 = (uint32_t)viewT;
    const float frac = (float)(viewT - (double)t0);
    for (int t = 0; t < playerCount; ++t)
    {
        if (!targets[t].canBeHit) continue;
        const FxVec3 ha = players[t].GetPositionAtTick(t0);
        const FxVec3 hb = players[t].GetPositionAtTick(t0 + 1);
        targets[t].x = ha.x.ToFloat() + (hb.x.ToFloat() - ha.x.ToFloat()) * frac;
        targets[t].y = ha.y.ToFloat() + (hb.y.ToFloat() - ha.y.ToFloat()) * frac;
        targets[t].z = ha.z.ToFloat() + (hb.z.ToFloat() - ha.z.ToFloat()) * frac;
    }

    // いちばん手前の敵1人だけに当たる。壁があればそこで止まる
    const ShotHit hit = JudgeShot(ray, targets, playerCount, mapObstacles);

    // 診断用：クライアントの [Late] 行と tick で突き合わせる。申告のある射撃（人間）だけ出す
    if (hit.target >= 0 && shot.viewTick != 0)
    {
        const ShotTarget& s = targets[hit.target];
        std::printf("[Hit] p%d tick=%u view=%.2f used=%.2f est=%.2f rtt=%u qw=%u pos=(%.3f,%.3f,%.3f) eye=(%.3f,%.3f,%.3f) %s\n",
            shooter, shot.fireTick, declView, viewT, nowT - estBack,
            peers[shooter]->roundTripTime, shot.queueWait,
            s.x, s.y, s.z, ray.ox, ray.oy, ray.oz, hit.head ? "head" : "body");
    }
    return hit;
}

void GameSession::ResolveShots(const PendingShot* shots, int count)
{
    // 1) 弾ごとに、当たる相手を探す。誰が生きているかは tick の始めのまま見る
    LandedHit hits[MAX_SHOTS_PER_TICK];
    int  fromShot[MAX_SHOTS_PER_TICK] = {};   // その当たりを出した弾
    bool isHead[MAX_SHOTS_PER_TICK] = {};
    int  n = 0;
    for (int k = 0; k < count; ++k)
    {
        stats.Fired(shots[k].shooter);   // 成績：撃った弾（B2d-1）
        const ShotHit h = FindShotTarget(shots[k]);
        if (h.target < 0) continue;
        const WeaponDef& wd = GetWeaponDef(shots[k].weaponId);
        hits[n].target = h.target;
        hits[n].damage = h.head ? wd.headDamage : wd.bodyDamage;
        fromShot[n] = k;
        isHead[n] = h.head;
        ++n;
    }
    if (n == 0) return;

    // 2) まとめて HP を減らす。HP が 0 になった人は、全部の弾を受けてからまとめて倒す。
    //    同じ tick に撃ち合った2人は、両方倒れる（相討ち）
    const int downed = ApplyHits(hits, n, players, playerCount);

    // 3) 当たりを全員へ知らせる。GameState と同じ下りのキューに通すので、NetSim と ATD の遅延が
    //    同じだけ掛かり、この tick の GameState より必ず先に届く。ラウンド終了（4）よりも先に並ぶ
    const double now = NowMs();
    for (int j = 0; j < n; ++j)
    {
        const PendingShot& s = shots[fromShot[j]];
        HitResultPacket hit{};
        hit.shooterID = (uint8_t)s.shooter;
        hit.targetID = (uint8_t)hits[j].target;
        hit.damage = hits[j].damage; hit.isHeadshot = isHead[j]; hit.remainingHP = hits[j].remainingHp;
        // 撃った側の tick 番号。クライアントは自分の命中予測とこの番号で突き合わせる
        hit.fireTick = s.fireTick;
        ReplayPacket(&hit, sizeof(hit));   // リプレイ（R1）
        for (int p = 0; p < playerCount; ++p)
            QueueDown(p, &hit, sizeof(hit), ENET_PACKET_FLAG_RELIABLE, now);
        // 当たった2人は、しばらく交戦のまま（ATD を出入りで揺らさない、step6）
        HoldEngageOnHit(s.shooter, hits[j].target);
        // 計測（step6b）：倒した・倒されたを数える。HP を 0 にした1発だけがキル（同じ tick に重ねて当たっても1回）
        if (hits[j].killed) { ++statKills[s.shooter]; ++statDeaths[hits[j].target]; }
        stats.Hit(s.shooter, hits[j].target, isHead[j], hits[j].dealt, hits[j].killed);   // 成績（B2d-1）
    }

    // 4) 誰かが倒れたら、ルールに1回だけ知らせる。ラウンドを終えるかどうかはルールが決める
    //    （ラウンド制なら、生き残りが1チームならそのチームの勝ち、全員倒れたら引き分け）
    if (downed > 0) rules->OnKilled(*this);
}

void GameSession::QueueToAll(const void* data, size_t size)
{
    ReplayPacket(data, size);   // リプレイ（R1）：ラウンドの終わり
    double now = NowMs();
    for (int p = 0; p < playerCount; ++p)
        QueueDown(p, data, size, ENET_PACKET_FLAG_RELIABLE, now);
}

void GameSession::SendToAll(const void* data, size_t size)
{
    ReplayPacket(data, size);   // リプレイ（R1）：ラウンドの始まり・試合の終わり
    for (int i = 0; i < playerCount; ++i)
    {
        // 切断中の席へは送らない。ENet はピアの構造体を使い回すので、別の接続に届いてしまう
        // （止めずに続けるモードでは、切断中の席があるまま試合が進む）
        if (!peers[i] || dropped[i]) continue;
        SendTo(peers[i], data, size, ENET_PACKET_FLAG_RELIABLE);
    }
}

void GameSession::SendToPresent(const void* data, size_t size)
{
    ReplayPacket(data, size);   // リプレイ（R1）：猶予が切れたときの試合の終わり
    // 猶予が切れたときの決着は、ルールがここで GameEnd を送る。管理ページの要約に勝ちを残す（M3）
    if (size >= sizeof(GameEndPacket) && ((const uint8_t*)data)[0] == (uint8_t)PacketType::GameEnd)
    {
        GameEndPacket gp{};
        std::memcpy(&gp, data, sizeof(gp));
        winnerTeam = gp.winnerTeam;
    }
    for (int i = 0; i < playerCount; ++i)
    {
        if (dropped[i] || !peers[i]) continue;
        SendTo(peers[i], data, size, ENET_PACKET_FLAG_RELIABLE);
    }
}

void GameSession::CloseMatch()
{
    // 残ったピアも明示的に切る。GameEnd が届かないと
    // クライアントが死んだ試合に留まり、次の試合に古い接続が混ざる。
    // disconnect_later なので送信済みの信頼パケットは流し切られる。
    // 切断中の席のピアは、もう別の接続に使い回されているかもしれないので触らない
    for (int i = 0; i < playerCount; ++i)
        if (peers[i] && !dropped[i] && peers[i]->state == ENET_PEER_STATE_CONNECTED)
            enet_peer_disconnect_later(peers[i], 0);
    // 管理ページの要約：閉じた時刻と終わり方。FinishMatch を通らずに閉じたら、勝ちは決まっていない（M3）
    if (!finished)
    {
        endedUnixMs = UnixMs();
        if (!resultSet) endReason = (endHint == END_SCORE) ? END_CLOSED : endHint;
    }
    finished = true;
    CloseReplay();   // リプレイを閉じる（R1）。勝ちと終わり方が決まった後に
}

void GameSession::FinishMatch(const GameEndPacket& gp)
{
    // 管理ページの要約に残す勝ちと終わり方（M3）
    winnerTeam = gp.winnerTeam;
    endReason = endHint;
    resultSet = true;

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
    PrintAtdStats();   // ATD の計測（step6b）
    PrintDetectStats();   // チートの検知の数（M4）

    // 試合終了は直接送り、直後に接続を切る。キューに残した分（最後のヒット結果と
    // ラウンド終了）は二度と送れなくなるので、遅延を待たずにここで全部出す
    FlushDown(NowMs(), true);

    SendToAll(&gp, sizeof(gp));
    CloseMatch();
}

uint8_t GameSession::SeatFlags(int i) const
{
    uint8_t f = 0;
    if (clientStatsAtMs[i] != 0.0)
    {
        f |= SEAT_STATS;
        if (clientStats[i].flags & CLIENT_STATS_BOT) f |= SEAT_BOT;
        if (clientStats[i].flags & CLIENT_STATS_RELAY) f |= SEAT_RELAY;
    }
    // 中継（RelayServer）は同じ機械から送ってくる。IP はここで見るだけで、どこにも残さない
    if (!dropped[i] && peers[i] && peers[i]->address.host == ENET_HOST_TO_NET_32(0x7F000001u)) f |= SEAT_LOOPBACK;
    return f;
}

void GameSession::AddConnEvent(int slot, uint8_t kind, uint8_t flags, uint32_t valueMs)
{
    AdminConnEvent e{};
    e.ts = UnixMs();
    e.sessionId = sessionId;
    e.seat = (uint8_t)slot;
    e.kind = kind;
    e.flags = (uint8_t)(flags | ((SeatFlags(slot) & SEAT_RELAY) ? CONN_RELAY : 0));
    e.valueMs = valueMs;
    connEvents.push_back(e);
    if (connEvents.size() > 64) connEvents.erase(connEvents.begin());   // GameServer が毎ループ取り出すので、普通は溜まらない
}

void GameSession::NoteMigrate(int slot, uint32_t stallMs, bool ipChanged)
{
    if (slot < 0 || slot >= playerCount) return;
    ++migrations[slot];
    if (stallMs > stallMaxMs[slot]) stallMaxMs[slot] = stallMs;
    AddConnEvent(slot, CONN_MIGRATE, ipChanged ? CONN_IP_CHANGED : 0, stallMs);
}

void GameSession::CountTraffic(int slot, int dir, const void* data, size_t size)
{
    if (slot < 0 || slot >= playerCount || size < 1) return;
    const uint8_t type = *(const uint8_t*)data;
    const int kind = (type < TRAFFIC_HANDSHAKE) ? type : 0;   // 知らない種類は 0 にまとめる
    AdminTrafficCell& c = (dir == 0) ? traffic[slot].up[kind] : traffic[slot].down[kind];
    ++c.count;
    c.bytes += (uint32_t)size;
}

void GameSession::CountJoin(int slot)
{
    if (slot < 0 || slot >= playerCount) return;
    AdminSeatTraffic& t = traffic[slot];
    const int join = (int)PacketType::JoinSession;
    ++t.up[TRAFFIC_HANDSHAKE].count;
    t.up[TRAFFIC_HANDSHAKE].bytes += sizeof(ClientHelloPacket);
    ++t.down[TRAFFIC_HANDSHAKE].count;
    t.down[TRAFFIC_HANDSHAKE].bytes += sizeof(ServerHelloPacket);
    ++t.up[join].count;
    t.up[join].bytes += sizeof(JoinSessionPacket);
}

void GameSession::CountMigrate(int slot, int dir, size_t size)
{
    if (slot < 0 || slot >= playerCount) return;
    AdminTrafficCell& c = (dir == 0) ? traffic[slot].up[TRAFFIC_MIGRATE] : traffic[slot].down[TRAFFIC_MIGRATE];
    ++c.count;
    c.bytes += (uint32_t)size;
}

void GameSession::TakeUdpIn(ENetHost* host, std::vector<AdminTrafficCell>& udpIn)
{
    // 切れている席の接続は、もうその席のものではない（番号は次の接続に使い回される）
    for (int i = 0; i < playerCount; ++i)
    {
        if (dropped[i] || !peers[i]) continue;
        const size_t k = (size_t)(peers[i] - host->peers);
        if (k >= udpIn.size()) continue;
        traffic[i].udpInDatagrams += udpIn[k].count;
        traffic[i].udpInBytes += udpIn[k].bytes;
        udpIn[k] = AdminTrafficCell{};
    }
}

bool GameSession::FillTraffic(int slot, AdminSeatTraffic& t) const
{
    if (slot < 0 || slot >= playerCount) return false;
    t = traffic[slot];
    t.sessionId = sessionId;
    t.seat = (uint8_t)slot;
    return true;
}

void GameSession::SampleAdmin(AdminMatchLive& live)
{
    using namespace MatchReport;
    live = AdminMatchLive{};
    live.sessionId = sessionId;
    live.startedMs = startedUnixMs;
    live.mode = (uint8_t)mode;
    live.seats = (uint8_t)playerCount;
    live.phase = rules->InInterval() ? MATCH_INTERVAL : (rules->ShouldPause(*this) ? MATCH_PAUSED : MATCH_ROUND);
    live.round = Sat8(rules->RoundsPlayed() + 1.0);
    ResumeSessionPacket rp{};
    rules->FillResume(rp);   // チームごとの獲得ラウンド
    for (int t = 0; t < ADMIN_SEATS && t < MAX_TEAMS; ++t) live.teamRounds[t] = rp.teamRounds[t];
    live.roundRemainS = (uint16_t)(rules->RoundRemainTicks() / 60);
    CopyName(live.map, GetMap(activePattern).name);
    Detect::FillRules(detectMode, live.detectRules);   // 検知のモードと外す線（M4b）

    const double now = NowMs();
    for (int i = 0; i < playerCount; ++i)
    {
        AdminSeatLive& s = live.seat[i];
        s.state = out[i] ? SEAT_OUT : left[i] ? SEAT_LEFT : (dropped[i] ? SEAT_DROPPED : SEAT_PLAYING);
        s.team = team[i];
        s.flags = SeatFlags(i);
        // 申告は 3秒以内に届いたものだけ使う（届かなくなったら空欄にする）
        const bool fresh = clientStatsAtMs[i] != 0.0 && now - clientStatsAtMs[i] < 3000.0;
        if (!fresh) s.flags = (uint8_t)(s.flags & ~SEAT_STATS);
        s.alive = players[i].alive ? 1 : 0;
        if (!dropped[i] && peers[i])
        {
            s.rttMs = Sat16(peers[i]->roundTripTime);
            s.rttVarMs = Sat16(peers[i]->roundTripTimeVariance);
            seatAccum[i].AddSecond(peers[i]->roundTripTime, outLossPct[i]);
        }
        s.upLossPct = outLossPct[i];
        s.atdMs = Sat8(atdDelayMs[i]);
        s.queue = Sat8((double)inputQueue[i].size());
        s.starve = Sat16((double)(starveCount[i] - sampleStarve[i]));
        s.hold = Sat16((double)(holdCount[i] - sampleHold[i]));
        sampleStarve[i] = starveCount[i];
        sampleHold[i] = holdCount[i];
        s.kills = Sat16(statKills[i]);
        s.deaths = Sat16(statDeaths[i]);
        if (fresh)
        {
            const ClientStatsValues& c = clientStats[i];
            s.cRttMs = Sat16(c.rttMs);
            s.cInLoss10 = Sat16(c.inLossPct * 10.0);
            s.cJitter10 = Sat16(c.arrivalJitterMs * 10.0);
            s.cFps10 = Sat16(c.fps * 10.0);
            s.cTickRate10 = Sat16(c.tickRate * 10.0);
            seatAccum[i].AddClient(c.inLossPct, c.arrivalJitterMs, c.fps);
        }
        everFlags[i] = (uint8_t)(everFlags[i] | (s.flags & (SEAT_BOT | SEAT_RELAY | SEAT_LOOPBACK)));
        Detect::FillAdmin(detect[i], detect[i].oldView.InWindow(serverSimTick), live.detect[i]);   // 検知の数と線までの近さ（M4b）
    }
}

void GameSession::FillSummary(AdminMatchSummary& sum) const
{
    using namespace MatchReport;
    sum = AdminMatchSummary{};
    sum.sessionId = sessionId;
    sum.startedMs = startedUnixMs;
    sum.endedMs = endedUnixMs != 0 ? endedUnixMs : UnixMs();
    sum.mode = (uint8_t)mode;
    sum.seats = (uint8_t)playerCount;
    sum.endReason = endReason;
    sum.winnerTeam = winnerTeam;
    sum.rounds = Sat8(rules->RoundsPlayed());
    sum.atdOn = atdEnabled ? 1 : 0;
    ResumeSessionPacket rp{};
    rules->FillResume(rp);
    for (int t = 0; t < ADMIN_SEATS && t < MAX_TEAMS; ++t) sum.teamRounds[t] = rp.teamRounds[t];
    CopyName(sum.map, GetMap(activePattern).name);
    Detect::FillRules(detectMode, sum.detectRules);   // 検知のモードと外す線（M4b）

    for (int i = 0; i < playerCount; ++i)
    {
        AdminSeatSummary& s = sum.seat[i];
        s.team = team[i];
        s.flags = everFlags[i];
        s.outcome = kicked[i] ? OUTCOME_KICKED : out[i] ? OUTCOME_OUT : left[i] ? OUTCOME_LEFT
            : (dropped[i] ? OUTCOME_DROPPED : OUTCOME_PLAYED);
        s.kills = Sat16(statKills[i]);
        s.deaths = Sat16(statDeaths[i]);
        s.drops = drops[i];
        s.reconnects = reconnects[i];
        s.migrations = migrations[i];
        s.stallMaxMs = Sat16(stallMaxMs[i]);
        seatAccum[i].Fill(s);
        Detect::FillAdmin(detect[i], 0, sum.detect[i]);   // 試合の終わりの検知の記録（M4b）
        stats.Fill(i, sum.result[i]);                     // 成績（B2d-1）
        // ATD（[ATDSTAT] と同じ値）
        s.downAvgMs = Sat16(statTicks ? statDownSum[i] / statTicks : 0.0);
        s.atdAvgMs = Sat16(statEngagedTicks[i] ? statDelaySum[i] / statEngagedTicks[i] : 0.0);
        s.engagedTicks = statEngagedTicks[i];
        // ラグ補償（ViewStats）
        const ViewStats& v = viewStats[i];
        s.shots = v.shots;
        s.declared = v.declared;
        s.clamped = v.clamped;
        if (v.declared > 0)
        {
            s.viewDiff100 = SatS16(v.sumDiff / v.declared * 100.0);
            s.viewAbs100 = Sat16(v.sumAbs / v.declared * 100.0);
        }
        for (int b = 0; b < ADMIN_REWIND_BUCKETS; ++b) s.rewind[b] = Sat16(rewindHist[i][b]);
        // 入力の推測（[GameSession] の行と同じ値。向きは本番の外挿の方）
        const GuessStats& g = guessStats[i];
        s.guesses = starveCount[i];
        s.holds = holdCount[i];
        s.judged = g.judged;
        s.moveMiss = g.moveMiss;
        s.fireMiss = g.fireMissMasked;
        s.aimMiss = g.aimMissExtrap;
        if (g.judged > 0) s.aimErr100 = Sat16((double)g.aimErrExtrap / g.judged * 360.0 / 65536.0 * 100.0);
    }

    // 交戦した2人組（[ATDSTAT] pair と同じ）
    for (int a = 0; a < playerCount; ++a)
    {
        for (int b = a + 1; b < playerCount; ++b)
        {
            const uint32_t n = statPairTicks[a][b];
            if (n == 0 || sum.pairCount >= ADMIN_PAIRS) continue;
            AdminAtdPair& p = sum.pairs[sum.pairCount++];
            p.a = (uint8_t)a;
            p.b = (uint8_t)b;
            p.rawDiff10 = Sat16(statRawDiffSum[a][b] / n * 10.0);
            p.effDiff10 = Sat16(statEffDiffSum[a][b] / n * 10.0);
            p.ticks = n;
        }
    }

    // リプレイの大きさと SHA-256（R2、版7）。書かなかった・書けなかった試合は 0 のまま
    if (replay.Done())
    {
        sum.replayBytes = replay.Bytes() > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)replay.Bytes();
        std::memcpy(sum.replaySha256, replay.Sha256(), sizeof(sum.replaySha256));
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

    // この tick に撃たれた弾。全員を進めてから、まとめて判定する（step2b）
    PendingShot shots[MAX_SHOTS_PER_TICK];
    int shotCount = 0;

    for (int i = 0; i < playerCount; ++i)
    {
        // 切断中の人は入力が届かないので進めない（倒れた扱い。止めないモードだけここに来る）。
        // 進めると、入力が無いまま組み直しのログを毎秒出してしまう
        if (dropped[i]) continue;

        auto& q = inputQueue[i];

        // 溜まりすぎ。待つ処理がバッファを揺れに必要な深さに保つので、
        // QUEUE_RESYNC を超えるキューは揺れの吸収ではなく、詰まりの後に
        // まとめて届いた古い入力の溜まり。縮めるのは1秒に1tick なので、
        // 残すとその分の入力遅延が何十秒も続く（EC2 で 380ms が約20秒）。
        // 最新側で組み直して捨てる
        if (q.size() > QUEUE_RESYNC)
        {
            // チートの検知（M4）：入力の詰め込みの疑い。回線の詰まりの後でも起きるので、数えるだけ
            NoteDetect(i, Detect::Kind::Stuffing, "queue=" + std::to_string(q.size()));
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
            detect[i].viewLag.Reset();   // 合間に入力の tick だけ進んだ分を、画面の止まりと数えない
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
                detect[i].viewLag.Feed(nextTick[i], viewTick[i]);   // 画面が止まっていた長さ（古い申告の検知に使う）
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

            if (players[i].alive)
            {
                SimStep(simState[i], in, simWorld);
                FireEvent fire = WeaponStep(weapon[i], in, nextTick[i]);
                if (fire.fired && shotCount < MAX_SHOTS_PER_TICK)
                {
                    // その場では判定しない。全員の移動と射撃がそろってから、まとめて判定する（step2b）
                    PendingShot& s = shots[shotCount++];
                    s.shooter = i;
                    s.eye = simState[i].pos;
                    s.eye.y += SimConst::EYE_HEIGHT;
                    s.dir = fire.dir;   // リコイルは入っている
                    // 走りながら・跳びながらの弾はばらつく。乱数は libsodium で引くので、クライアントは先読みできない
                    const int32_t spread = Spread::Angle(simState[i]);
                    if (spread > 0)
                        s.dir = ShotDir(in.yaw, in.pitch, fire.recoil, Spread::Roll(spread, randombytes_random(), randombytes_random()));
                    s.weaponId = weapon[i].weaponId;
                    s.fireTick = nextTick[i];
                    s.viewTick = viewTick[i];
                    s.viewLag = detect[i].viewLag.Lag();
                    s.queueWait = queueWait[i];
                    firedFlag[i] = (uint8_t)(1 + fire.recoil);
                }
            }
            else
            {
                // 倒れた人は入力を受け付けない（動かない・撃たない・リロードしない）。
                // 物理（落下と減速）だけ進めるので、空中で倒れても床まで落ちて止まる（step2b）
                SimStep(simState[i], SimInput{}, simWorld);
            }

            lastAppliedTick[i] = nextTick[i];
            nextTick[i]++;
            tickBudget[i]--;                 // 進めた分だけクレジットを消費
        }

        players[i].x = simState[i].pos.x.ToFloat();
        players[i].y = simState[i].pos.y.ToFloat();
        players[i].z = simState[i].pos.z.ToFloat();
        players[i].UpdateColliders();
    }

    // 全員の移動と射撃がそろった。この tick の弾をまとめて判定する（step2b）。
    // 相手の位置は前の tick までの履歴から取るので、席を処理した順番には左右されない
    ResolveShots(shots, shotCount);

    // 全プレイヤーの位置を今回の serverSimTick で履歴保存（発砲判定より後）
    for (int i = 0; i < playerCount; ++i)
        players[i].SaveHistoryTick(serverSimTick, simState[i].pos);
}

void GameSession::ResetRound()
{
    for (int i = 0; i < playerCount; ++i)
    {
        // 猶予が切れて外れた人は出現しない（step2c）。切断中の人は、試合を止めていなければ
        // 次の tick に DownAbsentPlayers が倒す（止めているなら、戻るまでそのまま待つ）
        players[i].hp = out[i] ? 0 : 100;
        players[i].alive = !out[i];

        simState[i] = SimState{};
        const SpawnPoint& sp = MapSpawn(activePattern, mode, i);   // 出現地点はマップが決める（step2c）
        simState[i].pos = { Fixed::FromInt(sp.x), Fixed::FromInt(-1), Fixed::FromInt(sp.z) };
        players[i].x = simState[i].pos.x.ToFloat();
        players[i].y = simState[i].pos.y.ToFloat();
        players[i].z = simState[i].pos.z.ToFloat();
        players[i].UpdateColliders();

        // クライアントが再開する tick に合わせて組み直す
        inputQueue[i].clear();
        simStarted[i] = false;
        lastAppliedTick[i] = 0;      // 状態をリセットしたので tick 番号も無効にする
        lastInput[i] = SimInput{};
        WeaponInit(weapon[i], weapon[i].weaponId);
        tickBudget[i] = BURST_MAX;   // ラウンド開始時は貯金満タン
        starveRun[i] = 0;            // 番号を組み直すので連続カウントも畳む
        outLastTick[i] = 0;          // 合間の直前に届いて捨てた入力を、上りのロスと数えないよう数え直す（H2）
    }
    stats.RoundStart();   // 成績のアシストとファーストキルは、ラウンドごとに数え直す（B2d-1）

    // ATD と交戦はラウンドごとに始め直す
    for (int i = 0; i < MAX_PLAYERS; ++i)
    {
        atdDelayMs[i] = 0.0;
        atdMatchTo[i] = -1;
        for (int j = 0; j < MAX_PLAYERS; ++j) engageMs[i][j] = 0.0;
    }
    for (int i = 0; i < playerCount; ++i)
        inDelayQueue[i].clear(); // 前のラウンドの tick 番号なので持ち越さない
}
