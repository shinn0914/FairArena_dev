/**
  * @file GameServer.cpp
  * @brief ゲームサーバーのエントリーポイント。Linux 対応版。
  *        起動したらマッチメイカーへ TCP の常時接続で名乗り出て、予約を受けて試合を動かす。
  *        同じマシンでポートを変えて複数起動できる（--port）。
  *        停止の合図（SIGTERM・Ctrl+C）を受けたら新しい予約を断り、今の試合が全部終わってから終了する。
  *        クライアントとは、つないだらまず握手し、その後は全部を暗号化してやり取りする（S、Net/SecureChannel.h）。
  *        接続診断の問い合わせ（N1）には、ENet より先に、見えた送り元の住所を返す（Net/DiagEnet.h）。
  *        クライアントの外向きの住所が変わったら、接続を切らずに住所だけを書き換える（N3 の引っ越し、Net/Migrate.h）。
  */
#include "Link/TcpLink.h"   // winsock2.h を enet より先に読む
#include "Link/AdminLink.h"
#include "Link/StopSignal.h"
#ifdef _WIN32
#include <mswsock.h>   // SIO_UDP_CONNRESET
#endif
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include<cstdio>
#include <string>
#include <filesystem>
#include "GameSession.h"
#include "Sim/DeterminismTest.h"
#include "Link/ServiceMessages.h"
#include "Net/DiagEnet.h"
#include "Net/MigrateEnet.h"
#include "Net/SecureEnet.h"
#include "Net/SignKeys.h"

  /// @brief クライアント向け ENet の既定ポート。--port で変える（7800〜7805 を使う）
    static constexpr uint16_t DEFAULT_GAME_PORT = 7800;

/// @brief 同時に持てる試合の既定値（予約中を含む）。--capacity で変える
static constexpr int DEFAULT_CAPACITY = 200;

/// @brief 遊べるモード。ルールができたモードだけ立てる（2対2と4人戦は step2c から）。
///        マッチメイカーは、どのゲームサーバーも遊べないモードの券を断る。
///        どのモードを開けるかはここ1か所で決まる（人が選べるようになるのは step3）
static constexpr uint8_t SUPPORTED_MODES = (uint8_t)((1u << (unsigned)GameMode::Duel)
    | (1u << (unsigned)GameMode::Team) | (1u << (unsigned)GameMode::FreeForAll));

/**
 * @struct PendingSession
 * @brief MatchmakingServer から予約されたが、まだ両者が揃っていないセッション。
 *        先着順ペアリングを廃し、トークンでスロットを決める。
 */
struct PendingSession
{
    uint64_t  sessionID = 0;                  ///< 64bit。マッチングを再起動しても前の試合と重ならない
    GameMode  mode = GameMode::Duel;          ///< 席の数はモードで決まる
    uint8_t   token[MAX_PLAYERS][SESSION_TOKEN_BYTES] = {};   ///< 各スロットの鍵
    char      names[MAX_PLAYERS][PLAYER_NAME_MAX] = {};         ///< 各スロットの表示名（ゲストは空。B2c）
    ENetPeer* peer[MAX_PLAYERS] = {};         ///< 埋まったピア
    GameSession* session = nullptr;           ///< 全席がそろったら生成
    double    createdMs = 0.0;                ///< 期限切れ判定用
};

/// @brief 予約から両者が揃うまでの猶予。過ぎたら入室済みの側へ取り消しを伝えて破棄する。
///        普段の入室は1〜2秒（クライアントのモデル読み込み）。クライアントはこれより長く
///        （20秒）待つので、通常はサーバーが先に決めて伝える
static constexpr double PENDING_TIMEOUT_MS = 15000.0;


/// @brief 予約表（予約中と試合中の両方）。メインのループだけが触るのでロックは要らない
///        （以前は予約を受ける TCP のスレッドと共有していた）
static std::vector<PendingSession> g_pending;

/// @brief 停止の合図を受けた。新しい予約は断り、予約表が空になったら終了する
static bool g_draining = false;

/// @brief 最後の試合が終わってから終了するまで待つ時間。決着のパケットを届けきるため
static constexpr double DRAIN_LINGER_MS = 3000.0;

/// @brief 止めるとき、試合の結果（要約）にランクサーバーの返事が来るまで待つ上限（B2d-1）。来なければ結果を捨てて終える
static constexpr double DRAIN_ACK_WAIT_MS = 120000.0;

/// @brief 引っ越し（N3）の、接続ごとの状態。ENet のピアの並びと同じ番号で持つ（鍵は握手ごとに作り直す）
static std::vector<MigratePeerState> g_migrate;

/// @brief 引っ越しの数（1秒ごとにまとめてログに出す）
static MigrateStats g_migrateStats;

/// @brief 接続ごとの、届いた UDP の数と大きさ（A1）。ENet のピアの並びと同じ番号で持ち、intercept で数えて、毎ループ試合の席へ移す
static std::vector<AdminTrafficCell> g_udpIn;

/// @brief 1秒に扱う引っ越しのパケットの上限。印を確かめる手間を、偽のパケットの山で使わせない
static constexpr uint32_t MAX_MIGRATE_PER_SEC = 1000;

int GameSession::graceTicksSetting = 2700;   ///< 45秒
bool GameSession::allowDevPackets = false;   ///< --allow-devで有効
int GameSession::forcedPattern = -1;         ///< --map=N（--allow-dev のときだけ）
bool GameSession::atdEnabled = true;         ///< --atd=off で止める（--allow-dev のときだけ、step6）
Detect::Mode GameSession::detectMode = Detect::Mode::Record;   ///< --detect=off|record|enforce（M4。既定は記録だけ）
std::string GameSession::replayDir;          ///< --replay-dir（R1）。main で既定を入れる。--replay=off なら空
uint16_t GameSession::replayPort = 0;        ///< リプレイの名前に使うポート（main で入れる）

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/**
 * @brief マッチメイカーからの予約を受ける。受けたら予約表に積み、結果を返す。
 *        同じセッション ID が既にある・停止の合図を受けた後・定員いっぱい・遊べないモードなら断る
 *        （断られたマッチメイカーは、別のゲームサーバーで予約し直す）。
 */
static void HandleReserve(TcpLink::Conn& link, const SvcReserve& r, int capacity, double now)
{
    SvcReserveResult res{};
    res.sessionID = r.sessionID;
    res.accepted = 0;

    bool dup = false;
    for (const auto& ps : g_pending)
        if (ps.sessionID == r.sessionID) { dup = true; break; }

    if (dup)                                                      res.reason = SVC_DUPLICATE;
    else if (g_draining)                                          res.reason = SVC_NOT_ACCEPTING;
    else if ((int)g_pending.size() >= capacity)                   res.reason = SVC_FULL;
    else if ((unsigned)r.mode >= 8
        || (SUPPORTED_MODES & (1u << (unsigned)r.mode)) == 0)     res.reason = SVC_BAD_MESSAGE;
    else
    {
        PendingSession ps{};
        ps.sessionID = r.sessionID;
        ps.mode = r.mode;
        for (int s = 0; s < RuleOf(r.mode).players; ++s) std::memcpy(ps.token[s], r.tokens[s], SESSION_TOKEN_BYTES);
        std::memcpy(ps.names, r.names, sizeof(ps.names));   // 名前の一覧でクライアントへ渡す（版3、B2c）
        ps.createdMs = now;
        g_pending.push_back(ps);
        res.accepted = 1;
        res.reason = SVC_OK;
    }

    link.SendMsg((uint8_t)SvcType::ReserveResult, res, now);
    std::cout << "[GameServer] 予約 sid=" << r.sessionID
        << (res.accepted ? " 受付" : " 拒否 理由=");
    if (!res.accepted) std::cout << (int)res.reason;
    std::cout << "\n";
}

/// @brief 今の試合・予約・人数と、受付中か（マッチメイカーへの Load と、管理の数字で使う）
static SvcLoad CountLoad()
{
    SvcLoad ld{};
    for (const auto& ps : g_pending)
    {
        if (!ps.session) { ld.pending++; continue; }
        if (ps.session->IsFinished()) continue;
        ld.sessions++;
        ld.players += RuleOf(ps.mode).players;
    }
    ld.accepting = g_draining ? 0 : 1;   // 0 ならマッチメイカーはもう置かない
    return ld;
}

/**
 * @brief 毎秒の空き状況をマッチメイカーへ知らせる。生きている知らせも兼ねる。
 *        数はここで毎回数え直すので、試合終了の知らせ（SessionClosed）が
 *        切れている間に失われても、次の報告でマッチメイカー側が正しい値に戻る。
 */
static void SendLoad(TcpLink::Conn& link, double loopHz, double workAvgMs, double kbOut, double now)
{
    SvcLoad ld = CountLoad();
    ld.loopHz = (float)loopHz;
    ld.workAvgMs = (float)workAvgMs;
    ld.kbOutPerSec = (float)kbOut;
    link.SendMsg((uint8_t)SvcType::Load, ld, now);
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
    // 握手の前（版違いの古いクライアント）は暗号化せずに送る
    SecureChannel* ch = (SecureChannel*)peer->data;
    if (ch && ch->IsSecure()) SecureSend(peer, *ch, &cp, sizeof(cp), ENET_PACKET_FLAG_RELIABLE);
    else SendPlain(peer, &cp, sizeof(cp));
    enet_peer_disconnect_later(peer, 0);
}

/**
 * @brief 握手の前のクライアントから届いたパケット。握手1なら署名した握手2を返す。
 *        版4までのクライアントは暗号化を知らずに JoinSession を送ってくるので、版違いとして断る
 */
static void HandleHello(ENetPeer* peer, SecureChannel& ch, const SignKeyPair& signKey, const uint8_t* d, size_t n)
{
    if (n >= 1 && d[0] == (uint8_t)SecurePacketType::ClientHello)
    {
        ServerHelloPacket sh{};
        const SecureChannel::HelloResult r = ch.AcceptClient(d, n, signKey, sh);
        if (r == SecureChannel::HelloResult::Ok)
        {
            SendPlain(peer, &sh, sizeof(sh));
            return;
        }
        uint16_t ver = 0;
        if (n >= 1 + sizeof(uint16_t)) std::memcpy(&ver, d + 1, sizeof(ver));
        std::cout << "[GameServer] 握手を断りました 版=" << ver << " (" << n << "B)\n";
        CancelPeer(peer, CANCEL_VERSION);
    }
    else if (n >= 1 && (PacketType)d[0] == PacketType::JoinSession)
    {
        uint16_t ver = 0;
        if (n >= 1 + sizeof(uint16_t)) std::memcpy(&ver, d + 1, sizeof(ver));
        std::cout << "[GameServer] 暗号化の無い JoinSession を断りました 版=" << ver << " (" << n << "B)\n";
        CancelPeer(peer, CANCEL_VERSION);
    }
    // ほかは握手の前には受け付けない（捨てる）
}

/**
 * @brief JoinSession を照合し、スロットへ割り当てる。
 *        2枠揃ったら GameSession を生成する。トークンが合わなければ切断。
 */
static void HandleJoinSession(ENetHost* host, ENetPeer* peer,
    const JoinSessionPacket& jp, std::vector<GameSession*>& sessions)
{
    for (auto& ps : g_pending)
    {
        if (ps.sessionID != jp.sessionID) continue;

        const int seats = RuleOf(ps.mode).players;
        for (int s = 0; s < seats; ++s)
        {
            if (!SessionTokenEquals(ps.token[s], jp.token)) continue;

            // 同じピアからの再送。二重処理を避ける
            if (ps.peer[s] == peer) return;

            // 鍵を持っているのは本人だけなので、枠が埋まっていても差し替える。
            // Alt+F4 はプロセスが即死して ENet の切断通知が飛ばないため、
            // タイムアウト(8秒)より早く復帰すると、サーバーがまだ切断を
            // 認識していない状態で JoinSession が届く。
            if (ps.session && !ps.session->IsFinished())
            {
                // 猶予が切れて試合から外れた人は戻れない（step2c）。その人にとって試合はもう無い
                if (ps.session->IsSlotOut(s))
                {
                    std::cout << "[GameServer] JoinSession 拒否(外れた席) sid=" << jp.sessionID
                        << " slot=" << s << "\n";
                    CancelPeer(peer, CANCEL_UNKNOWN_SESSION);
                    return;
                }

                // 切れた後に「戻らない」を選んだ（版7）。戻さずに抜けた扱いにして、受け付けたことを伝えて切る。
                // 試合はほかの人で続く。サーバーがまだ切断に気づいていなければ、古い接続も Leave が切る
                if (jp.leave)
                {
                    ps.session->Leave(s, LEAVE_NOT_RETURNING);
                    std::cout << "[GameServer] JoinSession leave sid=" << jp.sessionID << " slot=" << s << "\n";
                    CancelPeer(peer, CANCEL_LEFT);
                    return;
                }

                ENetPeer* old = ps.peer[s];
                if (old && old != peer && old->state == ENET_PEER_STATE_CONNECTED)
                    enet_peer_disconnect_later(old, 0);

                ps.peer[s] = peer;
                ps.session->Reconnect(s, peer);
                std::cout << "[GameServer] Reconnect sid=" << jp.sessionID
                    << " slot=" << s << "\n";
                return;
            }

            // 始まる前に「抜ける」が届いた（版7）。席に座らせない。そろわないので、ほかの人の予約は期限で取り消される
            if (jp.leave)
            {
                CancelPeer(peer, CANCEL_LEFT);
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
                ps.session->SetSessionId(ps.sessionID);   // 管理ページへの試合の報告の見分け（M3）
                ps.session->SetNames(ps.names);           // 席ごとの表示名（Start で GameStart の後に送る。B2c）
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

/// @brief セッション ID と席から、今その席にいる接続を探す（いなければ nullptr）
static ENetPeer* FindSeatPeer(uint64_t sessionID, uint8_t slot)
{
    for (const auto& ps : g_pending)
        if (ps.sessionID == sessionID)
            return (slot < RuleOf(ps.mode).players) ? ps.peer[slot] : nullptr;
    return nullptr;
}

/// @brief 引っ越しのパケットを、その席の通信量に数える（A1）。dir は 0 上り・1 下り
static void CountMigrate(uint64_t sessionID, uint8_t slot, int dir, size_t size)
{
    for (auto& ps : g_pending)
        if (ps.sessionID == sessionID && ps.session) ps.session->CountMigrate(slot, dir, size);
}

/**
 * @brief 届いた UDP が引っ越し（N3）のパケットなら扱う。申し出なら問いを新しい住所へ送り、
 *        答えが合えば ENet の peer->address を新しい住所に書き換えて、止まっていた信頼パケットをすぐ送り直させる。
 * @return 引っ越しのパケットなら true（ENet には渡さない）
 */
static bool HandleMigrate(ENetHost* host)
{
    const MigrateKind kind = ClassifyMigrate(host->receivedData, host->receivedDataLength);
    if (kind == MigrateKind::None) return false;
    if (kind == MigrateKind::Challenge) return true;   // 問いはサーバーから出すもの。届いても捨てる

    static enet_uint32 windowStart = 0;
    static uint32_t handled = 0;
    const enet_uint32 now = enet_time_get();
    if (now - windowStart >= 1000) { windowStart = now; handled = 0; }
    if (handled >= MAX_MIGRATE_PER_SEC) { ++g_migrateStats.overLimit; return true; }
    ++handled;

    // セッション ID と席は、どの種類でも同じ位置にある
    MigrateResponsePacket head{};
    std::memcpy(&head, host->receivedData, offsetof(MigrateResponsePacket, challenge));
    ENetPeer* peer = FindSeatPeer(head.sessionID, head.slot);
    if (!peer || peer->state != ENET_PEER_STATE_CONNECTED) { ++g_migrateStats.unknownSeat; return true; }

    MigratePeerState& st = g_migrate[peer - host->peers];
    const ENetAddress from = host->receivedAddress;
    if (kind == MigrateKind::Request)
    {
        MigrateRequestPacket p{};
        std::memcpy(&p, host->receivedData, sizeof(p));
        MigrateChallengePacket challenge{};
        const MigrateVerdict v = OnMigrateRequest(st, p, from.host, from.port,
            peer->address.host, peer->address.port, NowMs(), challenge);
        // 印の合った申し出と、返した問いを数える（A1。印の合わない偽の申し出は数えない）
        if (v == MigrateVerdict::SendChallenge || v == MigrateVerdict::SameAddress) CountMigrate(head.sessionID, head.slot, 0, sizeof(p));
        if (v == MigrateVerdict::SendChallenge)
        {
            SendMigrate(host, from, challenge);
            CountMigrate(head.sessionID, head.slot, 1, sizeof(challenge));
        }
        else
        {
            // 住所は同じ（ただの途切れ）なら、戻った通信をすぐ流すため、送り直しの待ちだけ縮める
            if (v == MigrateVerdict::SameAddress) KickReliableResends(host, peer);
            g_migrateStats.Count(v);
        }
        return true;
    }

    MigrateResponsePacket p{};
    std::memcpy(&p, host->receivedData, sizeof(p));
    const MigrateVerdict v = OnMigrateResponse(st, p, from.host, from.port, NowMs());
    if (v != MigrateVerdict::Switch) { g_migrateStats.Count(v); return true; }
    CountMigrate(head.sessionID, head.slot, 0, sizeof(p));   // 合っていた答え（A1）

    // プレイヤーの IP はログに残さない。IP が変わったかとポートだけを出す
    std::cout << "[GameServer] Migrate sid=" << p.sessionID << " slot=" << (int)p.slot
        << " IP=" << (from.host == peer->address.host ? "同じ" : "変わった")
        << " ポート " << peer->address.port << "→" << from.port << "\n";
    // 管理ページ（M3）：止まっていた長さ（最後に届いてから）と、IP が変わったか。IP そのものは渡さない
    const enet_uint32 nowEnet = enet_time_get();
    const uint32_t stallMs = (nowEnet >= peer->lastReceiveTime) ? nowEnet - peer->lastReceiveTime : 0;
    for (auto& ps : g_pending)
        if (ps.sessionID == p.sessionID && ps.session) ps.session->NoteMigrate(p.slot, stallMs, from.host != peer->address.host);
    peer->address = from;
    KickReliableResends(host, peer);
    return true;
}

/// @brief 届いた UDP を、送り元の接続ごとに数える（A1）。ENet の頭の最初の2バイトは、こちらでのその接続の番号
///        （上の4ビットは印）。番号の接続の住所と、届いた住所が同じときだけ数える
static void CountUdpIn(ENetHost* host)
{
    if (host->receivedDataLength < sizeof(enet_uint16)) return;
    enet_uint16 head = 0;
    std::memcpy(&head, host->receivedData, sizeof(head));
    const size_t id = ENET_NET_TO_HOST_16(head) & ~(ENET_PROTOCOL_HEADER_FLAG_MASK | ENET_PROTOCOL_HEADER_SESSION_MASK);
    if (id >= host->peerCount || id >= g_udpIn.size()) return;   // 接続の前（番号がまだ無い）など
    const ENetPeer& peer = host->peers[id];
    if (peer.address.host != host->receivedAddress.host || peer.address.port != host->receivedAddress.port) return;
    ++g_udpIn[id].count;
    g_udpIn[id].bytes += (uint32_t)host->receivedDataLength;
}

/// @brief ENet が読む前に、接続診断（N1）と引っ越し（N3）のパケットを抜き出す。ほかは数えてから ENet に渡す（A1）
static int ENET_CALLBACK GameIntercept(ENetHost* host, ENetEvent*)
{
    if (DiagEnet::Answer(host, DiagService::Game)) return 1;
    if (HandleMigrate(host)) return 1;
    CountUdpIn(host);
    return 0;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    StopSignal::Install();

    uint16_t    gamePort = DEFAULT_GAME_PORT;
    int         capacity = DEFAULT_CAPACITY;
    std::string mmHost = "127.0.0.1";          ///< マッチメイカーの住所
    uint16_t    mmPort = MATCHMAKER_LINK_PORT;
    bool        bindLoopback = false;          ///< ローカル試験用：127.0.0.1 だけで待ち受ける
    int         mapArg = -1;                   ///< --map=N。--allow-dev が無ければ使わない
    bool        atdOff = false;                ///< --atd=off。--allow-dev が無ければ使わない（step6）
    std::string signKeyPath;                   ///< --sign-key。無ければ ~/keys/server_sign.der か開発用の鍵
    std::string replayDirArg;                  ///< --replay-dir。無ければ実行ファイルの隣の replays（R1）
    bool        replayOff = false;             ///< --replay=off。リプレイを書かない

    // 検証用: 猶予の長さを変える。短縮すれば30秒待たずに済み、
    // 伸ばせばアプリ再起動からの復帰も試せる。
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a.rfind("--port=", 0) == 0)
        {
            gamePort = (uint16_t)std::atoi(a.c_str() + 7);
        }
        else if (a.rfind("--capacity=", 0) == 0)
        {
            int c = std::atoi(a.c_str() + 11);
            if (c > 0) capacity = c;
        }
        else if (a.rfind("--mm=", 0) == 0)
        {
            // 例: --mm=127.0.0.1:7790（ポートを省けば 7790）
            std::string v = a.substr(5);
            size_t colon = v.find(':');
            mmHost = v.substr(0, colon);
            if (colon != std::string::npos) mmPort = (uint16_t)std::atoi(v.c_str() + colon + 1);
        }
        else if (a == "--bind-loopback")
        {
            bindLoopback = true;
        }
        else if (a.rfind("--grace-ms=", 0) == 0)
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
        else if (a.rfind("--map=", 0) == 0)
        {
            mapArg = std::atoi(a.c_str() + 6);
        }
        else if (a == "--atd=off")
        {
            atdOff = true;
        }
        else if (a.rfind("--sign-key=", 0) == 0)
        {
            signKeyPath = a.substr(11);
        }
        else if (a.rfind("--detect=", 0) == 0)
        {
            // チートの検知（M4）。off＝数えない、record＝数えるだけ（既定）、enforce＝外す線を越えた人を外す（M4e）
            Detect::Mode m{};
            if (Detect::ParseMode(a.substr(9), m)) GameSession::detectMode = m;
            else std::cout << "[GameServer] --detect は off・record・enforce のどれかです（記録だけのままにしました）\n";
        }
        else if (a.rfind("--replay-dir=", 0) == 0)
        {
            replayDirArg = a.substr(13);
        }
        else if (a == "--replay=off")
        {
            replayOff = true;
        }
    }
    std::cout << "[GameServer] 検知: " << Detect::ModeName(GameSession::detectMode)
        << (GameSession::detectMode == Detect::Mode::Enforce ? "（外す線を越えた人を外す）" : "") << "\n";

    // リプレイ（R1）。既定は実行ファイルの隣の replays。--replay=off なら書かない
    GameSession::replayPort = gamePort;
    if (!replayOff)
        GameSession::replayDir = !replayDirArg.empty() ? replayDirArg
        : (std::filesystem::path(argv[0]).parent_path() / "replays").string();
    std::cout << "[GameServer] リプレイ: " << (replayOff ? std::string("書かない") : GameSession::replayDir) << "\n";

    // 握手で署名する鍵。読めなければ起動しない（クライアントが誰もつなげなくなるので、黙って続けない）
    SignKeyPair signKey;
    std::string keyMessage;
    if (!ChooseServerSignKey(signKeyPath, signKey, keyMessage))
    {
        std::cerr << "[GameServer] 署名の鍵: " << keyMessage << "\n";
        return 1;
    }

    // ATD を止めるのは開発用（あり・なしを比べる計測のため）。本番で止まらないよう --allow-dev が要る
    if (atdOff)
    {
        if (!GameSession::allowDevPackets)
            std::cout << "[GameServer] --atd=off は --allow-dev と一緒のときだけ効きます（無視しました）\n";
        else
        {
            GameSession::atdEnabled = false;
            std::cout << "[GameServer] ATD off (dev)\n";
        }
    }

    // マップの固定は開発用。--allow-dev が無ければ効かない（本番で遮蔽の無いマップにならないように）
    if (mapArg >= 0)
    {
        if (!GameSession::allowDevPackets)
            std::cout << "[GameServer] --map は --allow-dev と一緒のときだけ効きます（無視しました）\n";
        else if (mapArg >= MapPatternCount())
            std::cout << "[GameServer] --map=" << mapArg << " のマップはありません（無視しました）\n";
        else
        {
            GameSession::forcedPattern = mapArg;
            std::cout << "[GameServer] map fixed: pattern " << mapArg << "\n";
        }
    }

    if (enet_initialize() != 0)
    {
        std::cerr << "[GameServer] ENet の初期化に失敗しました\n";
        return 1;
    }

    // 決定論の自己確認：クライアントの [DetTest] のハッシュと一致しなければならない
    const uint32_t detHash = RunDeterminismTest();
    printf("[DetTest] hash=%08X\n", detHash);

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    if (bindLoopback) enet_address_set_host(&address, "127.0.0.1");
    address.port = gamePort;

    // 接続の枠は「定員 × 最大人数」に少し余裕を足す（ENet の上限は 4095）
    size_t peerLimit = (size_t)capacity * MAX_PLAYERS + 16;
    if (peerLimit > 4095) peerLimit = 4095;
    ENetHost* server = enet_host_create(&address, peerLimit, 1, 0, 0);
    if (!server)
    {
        std::cerr << "[GameServer] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }
    // 接続診断の問い合わせ（N1）と引っ越し（N3）を、ENet より先に扱う
    g_migrate.assign(server->peerCount, MigratePeerState{});
    g_udpIn.assign(server->peerCount, AdminTrafficCell{});   // 届いた UDP を接続ごとに数える（A1）
    server->intercept = GameIntercept;
#ifdef _WIN32
    // Windows では、落ちたクライアントへ送った UDP の「ポートが閉じている」という返事が、
    // 次の受信のエラー（WSAECONNRESET）として返ってくる。ENet はそれを「もう届いていない」と
    // 受け取って受信を打ち切るので、切断に気づくまでの間（最長約20秒）、残っている人の入力と
    // 応答が遅れる（4人戦で3人落ちたら、残った人の RTT が 1秒近くまで伸び、入力が間引かれた）。
    // このエラーを出さないようにする。Linux（EC2）はもともと出さない
    {
        BOOL reportReset = FALSE;
        DWORD bytes = 0;
        WSAIoctl(server->socket, SIO_UDP_CONNRESET, &reportReset, sizeof(reportReset),
            nullptr, 0, &bytes, nullptr, nullptr);
    }
#endif

    std::cout << "[GameServer] 起動完了 ポート: " << gamePort << " 定員: " << capacity << "試合\n";
    // 通信の版と、毎 tick の GameState の大きさ（資料の数字と突き合わせる）
    std::cout << "[GameServer] protocol v" << PROTOCOL_VERSION
        << " GameState 2人=" << GameStateWireSize(2) << "B "
        << MAX_PLAYERS << "人=" << GameStateWireSize(MAX_PLAYERS) << "B\n";
    std::cout << "[GameServer] マッチメイカー: " << mmHost << ":" << mmPort << "\n";
    std::cout << "[GameServer] 署名の鍵: " << keyMessage << " 公開鍵=" << SignKeyFingerprint(signKey.publicKey) << "…\n";

    // 接続ごとの暗号化の状態。ENet のピアの並びと同じ番号で持ち、peer->data から指す
    // （GameSession も送るときに peer->data を使う）
    std::vector<SecureChannel> channels(server->peerCount);
    SecureDropStats dropped;

    // マッチメイカーへの常時接続。切れても試合は続け、間隔を広げて繋ぎ直す
    TcpLink::Connector mm;
    mm.SetTarget(mmHost, mmPort);
    double lastLoopHz = 0.0, lastWorkAvg = 0.0, lastKbOut = 0.0;   // 直近の [STAT] の値（Load に載せる）

    // ランクサーバーへ毎秒の数字を送る（管理ページ）。つながらなくても試合には関係しない
    AdminLink admin;
    admin.Configure("[GameServer]", ServiceKind::GameServer, gamePort, PROTOCOL_VERSION, INTERNAL_VERSION, detHash,
        __DATE__ " " __TIME__);

    // 停止の合図を受けた後の経過（S3）
    double drainLogMs = 0.0;      ///< 「残り N 試合」を最後に出した時刻
    double lingerUntilMs = 0.0;   ///< 試合が0になった後、ここまで待って終了する（0 = まだ）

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
    uint32_t statOverBudget = 0;               ///< この1秒に、処理時間が 1 tick を超えたループの数
    uint32_t lastStarveAll = 0, lastHoldAll = 0;   ///< 全員の推測と待ちの合計（管理の数字。[STAT] は席 0・1 だけ）

    // 60Hz の予算（1 tick）。眠る時間と、予算を超えたループを数えるのに使う
    constexpr double TICK_BUDGET_MS = 1000.0 / 60.0;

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
                // 握手を待つ。席は握手の後の JoinSession を受け取ってから
                // トークンで決める（先着順ペアリングは廃止）
                SecureChannel& ch = channels[event.peer - server->peers];
                ch.Reset();
                event.peer->data = &ch;
                g_migrate[event.peer - server->peers].Reset();
                g_udpIn[event.peer - server->peers] = AdminTrafficCell{};   // 前にこの番号を使った接続の分を消す（A1）
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // 握手の前は握手（と古いクライアントを断ること）だけ。握手の後は包んだパケットだけを受け、
                // ほどけないもの（書き換え・送り直し）は捨てる
                SecureChannel* ch = (SecureChannel*)event.peer->data;
                if (!ch || !ch->IsSecure())
                {
                    if (ch) HandleHello(event.peer, *ch, signKey, event.packet->data, event.packet->dataLength);
                    // 握手が済んだら、引っ越し（N3）の印の鍵も作っておく
                    if (ch && ch->IsSecure())
                    {
                        MigratePeerState& st = g_migrate[event.peer - server->peers];
                        st.ready = ch->MigrateKey(st.key);
                    }
                    enet_packet_destroy(event.packet);
                    continue;
                }
                const SecureChannel::OpenResult opened = SecureOpen(*ch, event.packet);
                if (opened != SecureChannel::OpenResult::Ok)
                {
                    dropped.Count(opened);
                    enet_packet_destroy(event.packet);
                    continue;
                }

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
                for (auto& ps : g_pending)
                    for (int s = 0; s < MAX_PLAYERS; ++s)
                        if (ps.peer[s] == event.peer) ps.peer[s] = nullptr;

                if (SecureChannel* ch = (SecureChannel*)event.peer->data) ch->Reset();   // 鍵を消す
                event.peer->data = nullptr;
                g_migrate[event.peer - server->peers].Reset();
            }
        }

        for (auto* session : sessions)
            session->Update(server);

        // 通信量（A1）：接続ごとに数えた届いた UDP を、試合の席へ移す
        for (auto* session : sessions)
            session->TakeUdpIn(server, g_udpIn);

        // 管理ページ：つながりの出来事（切断・復帰・猶予切れ・引っ越し、M3）。ランクサーバーが止まっていれば溜める
        for (auto* session : sessions)
            for (const AdminConnEvent& e : session->TakeConnEvents()) admin.SendRecord(AdminType::ConnEvent, e);

        // 管理ページ：検知（M4b）。外す線を越えたら、警告の出来事にもする（概要の警告の数と、出来事の一覧に出る）
        for (auto* session : sessions)
        {
            for (const AdminDetection& d : session->TakeDetections())
            {
                admin.SendRecord(AdminType::Detection, d);
                if (d.flags & DETECT_LINE)
                {
                    const bool kick = (d.flags & DETECT_KICKED) != 0;   // enforce で外した（M4e）
                    admin.SendEvent(2, kick ? "detect_kick" : "detect_line", "p" + std::to_string(d.seat) +
                        (kick ? " を外しました（" : " が外す線を越えました（") + AdminDetectKind(d.kind).name + "、" +
                        Detect::ModeName(GameSession::detectMode) + "） session=" + std::to_string(d.sessionId));
                }
            }
        }

        // --- マッチメイカーとの連絡 ---
        {
            double now = NowMs();
            if (mm.Update(now))
            {
                // 繋がった（繋ぎ直した）。名乗り、今の空き状況もすぐ知らせる
                SvcHello hello{};
                hello.role = LinkRole::GameServer;
                hello.buildHash = detHash;
                mm.Link().SendMsg((uint8_t)SvcType::Hello, hello, now);

                SvcRegister reg{};
                reg.clientVersion = PROTOCOL_VERSION;
                reg.gamePort = gamePort;
                reg.publicHost = 0;    // 0 = ロビーと同じ住所（同じマシン）。別のマシンは段階5
                reg.capacity = (uint16_t)capacity;
                reg.modeMask = SUPPORTED_MODES;
                mm.Link().SendMsg((uint8_t)SvcType::Register, reg, now);
                SendLoad(mm.Link(), lastLoopHz, lastWorkAvg, lastKbOut, now);
                std::cout << "[GameServer] マッチメイカーに接続しました\n";
            }

            bool wasOpen = mm.Link().IsOpen();
            mm.Link().Poll(now, [&](uint8_t type, const uint8_t* body, size_t size)
                {
                    switch ((SvcType)type)
                    {
                    case SvcType::HelloAck:
                        if (size >= sizeof(SvcHelloAck))
                        {
                            SvcHelloAck ack{}; std::memcpy(&ack, body, sizeof(ack));
                            if (!ack.accepted)
                                std::cout << "[GameServer] マッチメイカーに断られました 理由=" << (int)ack.reason << "\n";
                        }
                        break;
                    case SvcType::RegisterAck:
                        if (size >= sizeof(SvcRegisterAck))
                        {
                            SvcRegisterAck ack{}; std::memcpy(&ack, body, sizeof(ack));
                            if (ack.accepted)
                                std::cout << "[GameServer] 登録されました サーバー番号=" << ack.serverId << "\n";
                            else
                                std::cout << "[GameServer] 登録を断られました 理由=" << (int)ack.reason << "\n";
                        }
                        break;
                    case SvcType::Reserve:
                        if (size >= sizeof(SvcReserve))
                        {
                            SvcReserve r{}; std::memcpy(&r, body, sizeof(r));
                            HandleReserve(mm.Link(), r, capacity, now);
                        }
                        break;
                    default:
                        break;   // Ping など。届いたこと自体が生きている知らせ
                    }
                });

            // 3秒何も届かなければ切れたとみなす。繋ぎ直しは Connector が行う
            if (mm.Link().IsOpen() && now - mm.Link().LastRecvMs() > LINK_TIMEOUT_MS)
            {
                std::cout << "[GameServer] マッチメイカーから応答がありません。繋ぎ直します\n";
                mm.Link().Close();
            }
            if (wasOpen && !mm.Link().IsOpen())
                std::cout << "[GameServer] マッチメイカーとの接続が切れました（試合は続けます）\n";
        }

        // --- ランクサーバーとの連絡（つなぐ・切れたかを見る。数字は下の1秒ごとの集計で送る） ---
        admin.Update(NowMs());

        // 終わったセッションの予約と、揃わないまま期限切れになった予約を捨てる。
        // sessions の delete より前に実行すること（ポインタが生きている間に判定する）
        {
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

            // 消える試合と予約をマッチメイカーへ知らせる（空きがすぐ増える）。
            // 切れていて届かなくても、次の Load で数が正しくなる
            for (const auto& ps : g_pending)
            {
                bool done = ps.session ? ps.session->IsFinished()
                    : (now - ps.createdMs) > PENDING_TIMEOUT_MS;
                if (!done) continue;
                SvcSessionClosed sc{};
                sc.sessionID = ps.sessionID;
                sc.how = ps.session ? CLOSED_FINISHED : CLOSED_EXPIRED;
                mm.Link().SendMsg((uint8_t)SvcType::SessionClosed, sc, now);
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
                [&admin, gamePort](GameSession* s) {
                    if (!s->IsFinished()) return false;
                    // 試合の要約と成績（M3・B2d-1）。ランクサーバーが DB に書き終えた返事（Ack）が来るまで持って送り直す
                    AdminMatchSummary sum;
                    s->FillSummary(sum);
                    admin.SendAcked(AdminType::MatchSummary, sum.sessionId, gamePort, sum);
                    // 1人ずつの通信量（A1）。要約の後に、席ごとに1つずつ。ログにも合計を出す（計測で ENet の全体の数字と比べる）
                    AdminSeatTraffic t;
                    for (int seat = 0; s->FillTraffic(seat, t); ++seat)
                    {
                        admin.SendRecord(AdminType::MatchTraffic, t);
                        uint64_t upBytes = 0, downBytes = 0;
                        uint32_t upCount = 0, downCount = 0;
                        for (int k = 0; k < ADMIN_TRAFFIC_KINDS; ++k)
                        {
                            upCount += t.up[k].count;     upBytes += t.up[k].bytes;
                            downCount += t.down[k].count; downBytes += t.down[k].bytes;
                        }
                        std::cout << "[Traffic] sid=" << t.sessionId << " seat=" << seat
                            << " up=" << upCount << "pkt/" << upBytes << "B down=" << downCount << "pkt/" << downBytes
                            << "B udpIn=" << t.udpInDatagrams << "/" << t.udpInBytes << "B\n";
                    }
                    delete s;
                    return true;
                }),
            sessions.end());

        // 停止の合図（systemctl stop の SIGTERM、手元では Ctrl+C）。
        // 新しい予約は断り、予約中と試合中のものが全部終わったら終了する。
        // 入室を待っている予約も、約束した試合なので最後まで面倒を見る
        {
            double now = NowMs();
            if (!g_draining && StopSignal::Requested())
            {
                g_draining = true;
                drainLogMs = now;
                std::cout << "[GameServer] 停止の合図を受けました。新しい試合は受けず、残り "
                    << g_pending.size() << " 試合が終わったら終了します（もう一度で今すぐ終了）\n";
                SendLoad(mm.Link(), lastLoopHz, lastWorkAvg, lastKbOut, now);   // 受付停止をすぐ知らせる
                admin.SendEvent(0, "draining", "停止の合図を受けました。新しい試合は受けず、残り " +
                    std::to_string(g_pending.size()) + " 試合が終わったら止まります");
            }
            if (g_draining)
            {
                if (!g_pending.empty())
                {
                    if (now - drainLogMs >= 10000.0)
                    {
                        drainLogMs = now;
                        std::cout << "[GameServer] 受付停止中 残り " << g_pending.size() << " 試合\n";
                    }
                }
                else
                {
                    // 決着のパケットを届けきるため、少し待つ。全員が先に抜ければすぐ終える
                    if (lingerUntilMs == 0.0)
                    {
                        lingerUntilMs = now + DRAIN_LINGER_MS;
                        std::cout << "[GameServer] 試合が0になりました。終了します\n";
                    }
                    if (now >= lingerUntilMs || server->connectedPeers == 0)
                    {
                        // 試合の結果は、ランクサーバーが DB に書き終えた返事を待ってから終える（B2d-1）
                        if (admin.AckedCount() == 0) break;
                        if (now >= lingerUntilMs + DRAIN_ACK_WAIT_MS)
                        {
                            std::cout << "[GameServer] ランクサーバーの返事が来ないまま終了します（結果 " << admin.AckedCount() << " 件は残りません）\n";
                            break;
                        }
                        if (now - drainLogMs >= 10000.0)
                        {
                            drainLogMs = now;
                            std::cout << "[GameServer] 試合の結果 " << admin.AckedCount() << " 件の、ランクサーバーの返事を待っています\n";
                        }
                    }
                }
            }
        }

        // このループでの実処理時間（スリープを除く）
        double workMs = std::chrono::duration<double, std::milli>(clk::now() - loopBegin).count();
        statWorkSum += workMs;
        if (workMs > statWorkMax) statWorkMax = workMs;
        if (workMs > TICK_BUDGET_MS) ++statOverBudget;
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
            // ほどけずに捨てたパケット（書き換え・送り直し）。あった秒だけ出す
            if (dropped.Any())
            {
                printf("[GameServer] 捨てたパケット 印違い=%u 送り直し=%u 古い=%u 形違い=%u\n",
                    dropped.badTag, dropped.replay, dropped.tooOld, dropped.malformed);
                char text[160];
                std::snprintf(text, sizeof(text), "ほどけずに捨てたパケット 印違い=%u 送り直し=%u 古い=%u 形違い=%u",
                    dropped.badTag, dropped.replay, dropped.tooOld, dropped.malformed);
                admin.SendEvent(1, "dropped_packets", text);   // 管理ページの「攻撃の兆し」
                dropped = SecureDropStats{};
            }
            // 引っ越しの申し出のうち、住所が同じだったもの・断ったもの。あった秒だけ出す
            if (g_migrateStats.Any())
            {
                const MigrateStats& m = g_migrateStats;
                printf("[GameServer] 引っ越し 住所が同じ=%u 断った 知らない席=%u 印違い=%u 古い番号=%u 答え違い=%u 上限=%u\n",
                    m.sameAddress, m.unknownSeat, m.badMac, m.oldCounter, m.badAnswer, m.overLimit);
                if (m.unknownSeat + m.badMac + m.oldCounter + m.badAnswer + m.overLimit > 0)   // 住所が同じだけなら出さない
                {
                    char text[160];
                    std::snprintf(text, sizeof(text), "断った引っ越し 知らない席=%u 印違い=%u 古い番号=%u 答え違い=%u 上限=%u",
                        m.unknownSeat, m.badMac, m.oldCounter, m.badAnswer, m.overLimit);
                    admin.SendEvent(1, "migrate_refused", text);
                }
                g_migrateStats = MigrateStats{};
            }
            fflush(stdout);   // nohup 経由でも即ログに出す

            // 同じ値を毎秒マッチメイカーへ（空き状況と、生きている知らせを兼ねる）
            lastLoopHz = statLoops / sec;
            lastWorkAvg = statLoops ? statWorkSum / statLoops : 0.0;
            lastKbOut = sentB / sec / 1024.0;
            SendLoad(mm.Link(), lastLoopHz, lastWorkAvg, lastKbOut, NowMs());

            // ランクサーバーへ（管理ページ）。推測と待ちは、全部の試合の全員の合計（使わない席は 0 のまま）
            {
                uint32_t svAll = 0, hvAll = 0;
                for (auto* s : sessions)
                {
                    for (int slot = 0; slot < MAX_PLAYERS; ++slot)
                    {
                        svAll += s->GetStarveCount(slot);
                        hvAll += s->GetHoldCount(slot);
                    }
                }
                const SvcLoad ld = CountLoad();
                AdminGameMetrics am{};
                am.loopHz = (float)lastLoopHz;
                am.workAvgMs = (float)lastWorkAvg;
                am.workMaxMs = (float)statWorkMax;
                am.overBudget = (uint16_t)std::min<uint32_t>(statOverBudget, 0xFFFF);
                am.sessions = ld.sessions;
                am.pending = ld.pending;
                am.players = ld.players;
                am.accepting = ld.accepting;
                am.inKBps = (float)(recvB / sec / 1024.0);
                am.outKBps = (float)(sentB / sec / 1024.0);
                am.inPktps = (float)(recvPk / sec);
                am.outPktps = (float)(sentPk / sec);
                am.starve = (svAll >= lastStarveAll) ? svAll - lastStarveAll : 0;   // 試合が消えて減ったら 0
                am.hold = (hvAll >= lastHoldAll) ? hvAll - lastHoldAll : 0;
                lastStarveAll = svAll;
                lastHoldAll = hvAll;
                admin.SendMetrics(am, NowMs());
            }

            // 試合ごとの様子（管理ページ、M3）。つながっていなくても、要約の平均のために毎秒積む
            for (auto* s : sessions)
            {
                if (s->IsFinished()) continue;
                AdminMatchLive ml;
                s->SampleAdmin(ml);
                admin.SendLive(AdminType::MatchLive, ml, NowMs());
            }

            statLast = clk::now();
            statLoops = 0; statWorkSum = 0.0; statWorkMax = 0.0; statOverBudget = 0;
            lastSentPk = server->totalSentPackets;
            lastRecvPk = server->totalReceivedPackets;
            lastSentB = server->totalSentData;
            lastRecvB = server->totalReceivedData;
        }


        // 60Hz の予算から実処理時間を差し引いた分だけ眠る。
        // 固定16msだと実周期 = 16ms + 処理時間 になり、
        // 負荷が増えるほど GameState の配信レートが 60Hz を割る。
        double sleepMs = TICK_BUDGET_MS - workMs;
        if (sleepMs > 0.0)
            std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(sleepMs));
    }

    // 停止の合図で、試合が全部終わってから抜けてきた
    admin.SendBye(NowMs());   // 管理ページに「落ちた」ではなく「止めた」と出す
    mm.Link().Close();
    enet_host_flush(server);
    enet_host_destroy(server);
    enet_deinitialize();
    std::cout << "[GameServer] 終了しました\n";
    return 0;
}
