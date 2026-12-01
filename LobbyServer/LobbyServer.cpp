/**
 * @file LobbyServer.cpp
 * @brief ロビー（入口）のエントリーポイント。Linux 対応版。
 *        クライアントが最初に繋ぐ所（UDP 7778）。並ぶ人の版とモードを確かめて並び券を出し、
 *        組み合わせはマッチメイカー（TCP 127.0.0.1:7790）に任せる。試合の中身には関わらない。
 *
 *        ・つないできたら、まず握手する（S）。握手の後は全部を暗号化してやり取りする（Net/SecureChannel.h）。
 *          暗号化を知らない古いクライアント（版4まで）には、版違いを暗号化せずに伝えて切る
 *        ・JoinQueue を受けたら、版とモードを確かめて並び券（Ticket）をマッチメイカーへ送る
 *          後ろに参加券が付いていれば、署名・期限・使い回しを確かめ、通ればアカウントを並び券に載せる。だめならゲスト（B2c）
 *        ・並んでいた人が切断したら、券を取り消す（CancelTicket）
 *        ・Matched が来たら MatchFound（ゲームサーバーの住所と席の鍵）を、
 *          TicketFailed が来たら Rejected（理由はそのまま）を送る
 *        ・マッチメイカーとつながり直したら、持っている券を並んだ順に出し直す。
 *          つながらない時間が合わせて10秒になった券の人には、Rejected（サーバーなし）を送る
 *        ・停止の合図を受けたら、繋いでいる全員に「再起動します」を付けて切ってから終わる。
 *          クライアントは繋ぎ直して並び直す
 *        ・何も届かない間は眠る（最長 50ms）。届いたらすぐ起きる
 *        ・接続診断の問い合わせ（N1）には、ENet より先に、見えた送り元の住所を返す（Net/DiagEnet.h）
 */
#include "Link/TcpLink.h"   // winsock2.h を enet より先に読む
#include "Link/AdminLink.h"
#include "Link/StopSignal.h"
#include <enet/enet.h>
#include <iostream>
#include <vector>
#include <thread>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <unordered_map>
#include "Net/MatchPackets.h"
#include "Net/MatchPacketType.h"
#include "Net/DiagEnet.h"
#include "Net/SecureEnet.h"
#include "Net/SignKeys.h"
#include "Net/JoinTicket.h"
#include "Link/ServiceMessages.h"

 /// @brief クライアント向け ENet の待ち受けポート
static constexpr uint16_t LOBBY_PORT = 7778;

/// @brief 同時に繋げるクライアントの最大数
static constexpr size_t MAX_CLIENTS = 400;

/// @brief 受け付けるクライアントの最小の版。S4 で古い版を残すときは、ここを下げる
static constexpr uint16_t MIN_CLIENT_VERSION = PROTOCOL_VERSION;


/// @brief マッチメイカーにつながらない時間が、1枚の券で合わせてこれだけになったら断る。
///        置き場所が見つからないときの10秒（マッチメイカー側）とそろえる
static constexpr double MM_GIVEUP_MS = 10000.0;

/// @brief 組めたアカウントを覚えておく長さ。その間に同じアカウントが並んだら、ゲストとして並べる（二重参加を防ぐ。v8 の12a、B2c）
static constexpr double MATCHED_HOLD_MS = 60000.0;

static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/// @brief 今の UNIX ミリ秒（参加券の期限と比べる。ランクサーバーと同じ機械の時計。B2c）
static int64_t UnixMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

/**
 * @struct LobbyClient
 * @brief 繋いでいるクライアント1人。
 */
struct LobbyClient
{
    ENetPeer* peer = nullptr;
    uint32_t  ticketId = 0;          ///< 並び券の番号（0 = 並んでいない）
    uint16_t  version = 0;
    GameMode  mode = GameMode::Duel;
    double    noMatchmakerMs = 0.0;  ///< 並んでから、マッチメイカーにつながっていなかった時間の合計
    double    queuedAtMs = 0.0;      ///< 並んだ時刻（組めるまでの待ち時間を管理ページに出す）
    // 参加券で確かめたアカウント（B2c）。ゲストは accountId が 0 で、ほかも 0
    int64_t   accountId = 0;
    uint8_t   ticketFlags = 0;       ///< SVC_TICKET_TEST
    float     mu = 0.0f, sigma = 0.0f;
    char      name[PLAYER_NAME_MAX] = {};
};

/// @brief この1秒に断った数（理由ごと、REJECT_* の順）。管理ページに送ったら 0 に戻す
static uint16_t g_rejects[AdminLobbyMetrics::REASONS] = {};

/// @brief 並ぶのを断る。理由と、受け付ける版の範囲を伝えてから切る。
///        握手の前（版違いの古いクライアント）は暗号化せずに送る
static void Reject(ENetPeer* peer, uint8_t reason)
{
    if (reason < AdminLobbyMetrics::REASONS)++g_rejects[reason];
    RejectedPacket rj{};
    rj.reason = reason;
    rj.minVersion = MIN_CLIENT_VERSION;
    rj.maxVersion = PROTOCOL_VERSION;
    SecureChannel* ch = (SecureChannel*)peer->data;
    if (ch && ch->IsSecure()) SecureSend(peer, *ch, &rj, sizeof(rj), ENET_PACKET_FLAG_RELIABLE);
    else SendPlain(peer, &rj, sizeof(rj));
    enet_peer_disconnect_later(peer, 0);
}

/**
 * @brief 握手の前のクライアントから届いたパケット。握手1なら署名した握手2を返す。
 *        版4までのクライアントは暗号化を知らずに JoinQueue を送ってくるので、版違いとして断る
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
        std::cout << "[Lobby] 握手を断りました 版=" << ver << " (" << n << "B)\n";
        Reject(peer, REJECT_VERSION);
    }
    else if (n >= 1 && (MatchPacketType)d[0] == MatchPacketType::JoinQueue)
    {
        uint16_t ver = 0;
        if (n >= 1 + sizeof(uint16_t)) std::memcpy(&ver, d + 1, sizeof(ver));
        std::cout << "[Lobby] 暗号化の無い JoinQueue を断りました 版=" << ver << " (" << n << "B)\n";
        Reject(peer, REJECT_VERSION);
    }
    // ほかは握手の前には受け付けない（捨てる）
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    StopSignal::Install();

    bool        bindLoopback = false;         ///< ローカル試験用：127.0.0.1 だけで待ち受ける
    std::string mmHost = "127.0.0.1";          ///< マッチメイカーの住所
    uint16_t    mmPort = MATCHMAKER_LINK_PORT;
    std::string signKeyPath;                   ///< --sign-key。無ければ ~/keys/server_sign.der か開発用の鍵
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];
        if (a == "--bind-loopback")
        {
            bindLoopback = true;
        }
        else if (a.rfind("--sign-key=", 0) == 0)
        {
            signKeyPath = a.substr(11);
        }
        else if (a.rfind("--mm=", 0) == 0)
        {
            // 例: --mm=127.0.0.1:7790（ポートを省けば 7790）
            std::string v = a.substr(5);
            size_t colon = v.find(':');
            mmHost = v.substr(0, colon);
            if (colon != std::string::npos) mmPort = (uint16_t)std::atoi(v.c_str() + colon + 1);
        }
    }

    // 握手で署名する鍵。読めなければ起動しない（クライアントが誰もつなげなくなるので、黙って続けない）
    SignKeyPair signKey;
    std::string keyMessage;
    if (!ChooseServerSignKey(signKeyPath, signKey, keyMessage))
    {
        std::cerr << "[Lobby] 署名の鍵: " << keyMessage << "\n";
        return 1;
    }

    if (enet_initialize() != 0)
    {
        std::cerr << "[Lobby] ENet の初期化に失敗しました\n";
        return 1;
    }

    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    if (bindLoopback) enet_address_set_host(&address, "127.0.0.1");
    address.port = LOBBY_PORT;

    ENetHost* host = enet_host_create(&address, MAX_CLIENTS, 1, 0, 0);
    if (!host)
    {
        std::cerr << "[Lobby] ENetHost の作成に失敗しました\n";
        enet_deinitialize();
        return 1;
    }
    host->intercept = DiagEnet::LobbyIntercept;   // 接続診断の問い合わせに、ENet より先に答える（N1）

    // 名札。起動するたびに変わる。マッチメイカーは券を「名札＋券番号」で見分ける
    uint64_t instanceId = std::mt19937_64(std::random_device{}())();
    if (instanceId == 0) instanceId = 1;
    char idText[24];
    std::snprintf(idText, sizeof(idText), "%016llX", (unsigned long long)instanceId);

    std::cout << "[Lobby] 起動完了 ポート: " << LOBBY_PORT << "\n";
    std::cout << "[Lobby] protocol v" << MIN_CLIENT_VERSION << "〜v" << PROTOCOL_VERSION
        << " を受け付ける\n";
    std::cout << "[Lobby] マッチメイカー: " << mmHost << ":" << mmPort << " 名札=" << idText << "\n";
    std::cout << "[Lobby] 署名の鍵: " << keyMessage << " 公開鍵=" << SignKeyFingerprint(signKey.publicKey) << "…\n";

    // 参加券（B2c）：信じる公開鍵、使った券の乱数（券の期限まで覚える）、組めたばかりのアカウント（60秒）
    uint8_t ticketKeys[MAX_TRUSTED_TICKET_KEYS][crypto_sign_PUBLICKEYBYTES];
    const size_t ticketKeyCount = CollectTrustedTicketKeys(ticketKeys, MAX_TRUSTED_TICKET_KEYS);
    std::unordered_map<std::string, int64_t> usedNonces;   // 乱数 → 券の期限（UNIX ミリ秒）
    std::unordered_map<int64_t, double> recentlyMatched;   // アカウント → 覚えておく期限（NowMs）
    double nextPurgeMs = 0.0;
    std::cout << "[Lobby] 参加券の鍵: " << ticketKeyCount << " 個（本番 " << SignKeyFingerprint(PRODUCTION_TICKET_KEYS[0]) << "…"
        << (ticketKeyCount > PRODUCTION_TICKET_KEY_COUNT ? "・開発用" : "") << "）\n";

    // ランクサーバーへ毎秒の数字を送る（管理ページ）。つながらなくても並びには関係しない
    AdminLink admin;
    admin.Configure("[Lobby]", ServiceKind::Lobby, LOBBY_PORT, PROTOCOL_VERSION, INTERNAL_VERSION, 0, __DATE__ " " __TIME__);
    std::vector<uint32_t> statWaits;   ///< この1秒に組めた人の待ち時間（ミリ秒）

    // 接続ごとの暗号化の状態。ENet のピアの並びと同じ番号で持ち、peer->data から指す
    std::vector<SecureChannel> channels(host->peerCount);
    SecureDropStats dropped;

    // マッチメイカーへの常時接続。切れたら間隔を広げて繋ぎ直す
    TcpLink::Connector mm;
    mm.SetTarget(mmHost, mmPort);
    double lastPingMs = 0.0;

    std::vector<LobbyClient> clients;
    uint32_t nextTicketId = 1;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto   statLast = clk::now();
    int    statLoops = 0, statMatched = 0, statRejected = 0;
    double lastLoopMs = NowMs();

    auto FindByPeer = [&](ENetPeer* p) -> LobbyClient* {
        for (auto& c : clients) if (c.peer == p) return &c;
        return nullptr;
        };
    auto FindByTicket = [&](uint32_t id) -> LobbyClient* {
        if (id == 0) return nullptr;
        for (auto& c : clients) if (c.ticketId == id) return &c;
        return nullptr;
        };
    auto SendTicket = [&](const LobbyClient& c, double now) {
        SvcTicket t{};
        t.ticketId = c.ticketId;
        t.clientVersion = c.version;
        t.mode = c.mode;
        t.accountId = c.accountId;   // 参加券のアカウント（版3、B2c）。ゲストは 0
        t.flags = c.ticketFlags;
        t.mu = c.mu;
        t.sigma = c.sigma;
        std::memcpy(t.name, c.name, sizeof(t.name));
        mm.Link().SendMsg((uint8_t)SvcType::Ticket, t, now);
        };

    while (!StopSignal::Requested())
    {
        double now = NowMs();
        double dt = now - lastLoopMs;
        lastLoopMs = now;
        bool sentToClients = false;   // MatchFound / Rejected を積んだ（ループの最後にまとめて送り出す）

        // ===== クライアント（ENet） =====
        ENetEvent event{};
        // タイムアウト0：今キューにあるイベントだけ捌いて必ず抜ける。
        // 10ms待ちにすると到着が続く限り抜けられず、マッチメイカーとの連絡が飢餓状態になる。
        while (enet_host_service(host, &event, 0) > 0)
        {
            if (event.type == ENET_EVENT_TYPE_CONNECT)
            {
                std::cout << "[Lobby] クライアント接続\n";
                LobbyClient c;
                c.peer = event.peer;
                clients.push_back(c);
                SecureChannel& ch = channels[event.peer - host->peers];
                ch.Reset();
                event.peer->data = &ch;
            }
            else if (event.type == ENET_EVENT_TYPE_RECEIVE)
            {
                // 握手の前は握手（と古いクライアントを断ること）だけ。握手の後は包んだパケットだけを受け、
                // ほどけないもの（書き換え・送り直し）は捨てる
                SecureChannel* ch = (SecureChannel*)event.peer->data;
                if (!ch || !ch->IsSecure())
                {
                    if (ch) HandleHello(event.peer, *ch, signKey, event.packet->data, event.packet->dataLength);
                    sentToClients = true;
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
                        // 知らないモードだけ断る。どのモードを遊べるかはゲームサーバーが名乗り、
                        // 遊べるゲームサーバーが無いモードはマッチメイカーが断る（step2c）
                        if ((uint8_t)pkt.mode > (uint8_t)GameMode::FreeForAll) reject = REJECT_MODE;
                    }

                    LobbyClient* c = FindByPeer(event.peer);
                    if (reject != 0xFF)
                    {
                        Reject(event.peer, reject);
                        sentToClients = true;
                        std::cout << "[Lobby] JoinQueue 拒否 理由=" << (int)reject
                            << " 版=" << ver << " (" << n << "B)\n";
                    }
                    else if (c && c->ticketId == 0)
                    {
                        // 参加券（B2c）。付いていて確かめられたらアカウントとして、無い・だめならゲストとして並べる
                        c->accountId = 0;
                        c->ticketFlags = 0;
                        c->mu = c->sigma = 0.0f;
                        std::memset(c->name, 0, sizeof(c->name));
                        if (n >= sizeof(JoinQueuePacket) + sizeof(JoinTicket))
                        {
                            JoinTicket t{};
                            std::memcpy(&t, d + sizeof(JoinQueuePacket), sizeof(t));
                            const std::string nonce((const char*)t.body.nonce, sizeof(t.body.nonce));
                            const char* why = CheckJoinTicket(t, (uint8_t)pkt.mode, UnixMs(), ticketKeys, ticketKeyCount);
                            if (!why && usedNonces.count(nonce)) why = "使った券です";
                            if (!why && recentlyMatched.count(t.body.accountId)) why = "このアカウントは組めたばかりです";
                            if (why)
                                std::cout << "[Lobby] 参加券をゲストとして扱います（" << why << "）\n";
                            else
                            {
                                usedNonces[nonce] = t.body.expiresMs;
                                // 同じアカウントがほかの場所で並んでいたら、古い方を列から外して断る（落ちて起動し直したとき、すぐ並べるように）。
                                // 理由を付けて断るので、古い方は繋ぎ直して並び直さない（理由なしで切ると、互いに切り合った。B2c）
                                for (auto& o : clients)
                                {
                                    if (&o == c || o.ticketId == 0 || o.accountId != t.body.accountId) continue;
                                    if (mm.Link().IsOpen())
                                    {
                                        SvcCancelTicket ct{};
                                        ct.ticketId = o.ticketId;
                                        mm.Link().SendMsg((uint8_t)SvcType::CancelTicket, ct, now);
                                    }
                                    std::cout << "[Lobby] 同じアカウントの古い並びを外しました 券=#" << o.ticketId << "\n";
                                    o.ticketId = 0;
                                    Reject(o.peer, REJECT_DUPLICATE);
                                }
                                c->accountId = t.body.accountId;
                                c->ticketFlags = (t.body.flags & TICKET_TEST) ? SVC_TICKET_TEST : 0;
                                c->mu = t.body.mu;
                                c->sigma = t.body.sigma;
                                std::memcpy(c->name, t.body.name, sizeof(c->name));
                            }
                        }
                        c->ticketId = nextTicketId++;
                        c->version = ver;
                        c->mode = pkt.mode;
                        c->noMatchmakerMs = 0.0;
                        c->queuedAtMs = now;
                        // つながっていなければ、つながったときに出し直しでまとめて送る
                        if (mm.Link().IsOpen()) SendTicket(*c, now);
                        std::cout << "[Lobby] JoinQueue 受信 版=" << ver << " モード=" << (int)pkt.mode
                            << " 券=#" << c->ticketId << " アカウント=" << c->accountId << "\n";
                    }
                    // 並んでいる人の2回目の JoinQueue は何もしない
                }
                enet_packet_destroy(event.packet);
            }
            else if (event.type == ENET_EVENT_TYPE_DISCONNECT)
            {
                std::cout << "[Lobby] クライアント切断\n";
                LobbyClient* c = FindByPeer(event.peer);
                if (c && c->ticketId != 0 && mm.Link().IsOpen())
                {
                    // つながっていないときは送らない。マッチメイカーは外れたロビーの券を捨てていて、
                    // つながり直したときの出し直しにも、この券は入らない
                    SvcCancelTicket ct{};
                    ct.ticketId = c->ticketId;
                    mm.Link().SendMsg((uint8_t)SvcType::CancelTicket, ct, now);
                }
                clients.erase(std::remove_if(clients.begin(), clients.end(),
                    [&](const LobbyClient& x) { return x.peer == event.peer; }), clients.end());
                if (SecureChannel* ch = (SecureChannel*)event.peer->data) ch->Reset();   // 鍵を消す
                event.peer->data = nullptr;
            }
        }

        // ===== マッチメイカー（TCP の常時接続） =====
        if (mm.Update(now))
        {
            // 繋がった（繋ぎ直した）。名乗って、持っている券を並んだ順（券番号の順）に出し直す
            SvcHello hello{};
            hello.role = LinkRole::Lobby;
            hello.buildHash = 0;
            mm.Link().SendMsg((uint8_t)SvcType::Hello, hello, now);

            SvcLobbyRegister reg{};
            reg.instanceId = instanceId;
            mm.Link().SendMsg((uint8_t)SvcType::LobbyRegister, reg, now);

            std::vector<const LobbyClient*> queued;
            for (const auto& c : clients) if (c.ticketId != 0) queued.push_back(&c);
            std::sort(queued.begin(), queued.end(),
                [](const LobbyClient* a, const LobbyClient* b) { return a->ticketId < b->ticketId; });
            for (const auto* c : queued) SendTicket(*c, now);

            lastPingMs = now;
            std::cout << "[Lobby] マッチメイカーに接続しました（券 " << queued.size() << " 枚を出しました）\n";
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
                            std::cout << "[Lobby] マッチメイカーに断られました 理由=" << (int)ack.reason << "\n";
                    }
                    break;
                case SvcType::Matched:
                {
                    if (size < sizeof(SvcMatched)) break;
                    SvcMatched m{}; std::memcpy(&m, body, sizeof(m));
                    LobbyClient* c = FindByTicket(m.ticketId);
                    if (!c) break;   // 取り消した券。入らなければゲームサーバーが15秒で取り消す

                    MatchFoundPacket mf{};
                    mf.sessionID = m.sessionID;
                    std::memcpy(mf.sessionToken, m.token, SESSION_TOKEN_BYTES);   // oldToken は 0 のまま（版3まで）
                    mf.slot = m.slot;
                    mf.gameHost = m.gameHost;   // 0 = ロビーと同じ住所
                    mf.gamePort = m.gamePort;
                    // 席の鍵が入っているので、必ず包んで送る（並べるのは握手の済んだ人だけ）
                    SecureSend(c->peer, *(SecureChannel*)c->peer->data, &mf, sizeof(mf), ENET_PACKET_FLAG_RELIABLE);
                    sentToClients = true;
                    ++statMatched;
                    if (statWaits.size() < AdminLobbyMetrics::MAX_WAITS) statWaits.push_back((uint32_t)(now - c->queuedAtMs));
                    std::cout << "[Lobby] MatchFound 送信 券=#" << m.ticketId << " sessionID=" << m.sessionID
                        << " ポート=" << m.gamePort << "\n";
                    if (c->accountId != 0) recentlyMatched[c->accountId] = now + MATCHED_HOLD_MS;   // 60秒は同じアカウントをゲスト扱い（B2c）
                    c->ticketId = 0;
                    break;
                }
                case SvcType::TicketFailed:
                {
                    if (size < sizeof(SvcTicketFailed)) break;
                    SvcTicketFailed f{}; std::memcpy(&f, body, sizeof(f));
                    LobbyClient* c = FindByTicket(f.ticketId);
                    if (!c) break;
                    Reject(c->peer, f.reason);
                    sentToClients = true;
                    ++statRejected;
                    std::cout << "[Lobby] 断りました 券=#" << f.ticketId << " 理由=" << (int)f.reason << "\n";
                    c->ticketId = 0;
                    break;
                }
                default:
                    break;   // Ping など。届いたこと自体が生きている知らせ
                }
            });

        // 3秒何も届かなければ切れたとみなす。繋ぎ直しは Connector が行う
        if (mm.Link().IsOpen() && now - mm.Link().LastRecvMs() > LINK_TIMEOUT_MS)
        {
            std::cout << "[Lobby] マッチメイカーから応答がありません。繋ぎ直します\n";
            mm.Link().Close();
        }
        if (wasOpen && !mm.Link().IsOpen())
            std::cout << "[Lobby] マッチメイカーとの接続が切れました（券は持ったまま、繋ぎ直したら出し直します）\n";

        // 生きている知らせ（マッチメイカー側も3秒で切れたとみなす）
        if (mm.Link().IsOpen() && now - lastPingMs >= LINK_HEARTBEAT_MS)
        {
            lastPingMs = now;
            mm.Link().Send((uint8_t)SvcType::Ping, nullptr, 0, now);
        }

        // つながっていない間は、並んでいる券ごとに時間を足す。合わせて10秒で断る
        if (!mm.Link().IsOpen())
        {
            for (auto& c : clients)
            {
                if (c.ticketId == 0) continue;
                c.noMatchmakerMs += dt;
                if (c.noMatchmakerMs < MM_GIVEUP_MS) continue;
                Reject(c.peer, REJECT_NO_SERVER);
                sentToClients = true;
                ++statRejected;
                std::cout << "[Lobby] マッチメイカーにつながりません。断りました 券=#" << c.ticketId << "\n";
                c.ticketId = 0;
            }
        }

        if (sentToClients) enet_host_flush(host);

        // ===== ランクサーバー（つなぐ・切れたかを見る。数字は下の1秒ごとの集計で送る） =====
        admin.Update(now);

        // 期限の過ぎた券の乱数と、覚えておく長さの過ぎたアカウントを忘れる（1秒ごと。B2c）
        if (now >= nextPurgeMs)
        {
            const int64_t unixNow = UnixMs();
            for (auto it = usedNonces.begin(); it != usedNonces.end(); )
                it = (it->second <= unixNow) ? usedNonces.erase(it) : std::next(it);
            for (auto it = recentlyMatched.begin(); it != recentlyMatched.end(); )
                it = (it->second <= now) ? recentlyMatched.erase(it) : std::next(it);
            nextPurgeMs = now + 1000.0;
        }

        // ===== 1秒ごとの集計 =====
        ++statLoops;
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;
            int tickets = 0;
            for (const auto& c : clients) if (c.ticketId != 0) ++tickets;

            printf("[LOBBYSTAT] clients=%zu tickets=%d mm=%d matched/s=%.1f rejected/s=%.1f loopHz=%.1f\n",
                clients.size(), tickets, mm.Link().IsOpen() ? 1 : 0,
                statMatched / sec, statRejected / sec, statLoops / sec);
            // ほどけずに捨てたパケット（書き換え・送り直し）。あった秒だけ出す
            if (dropped.Any())
            {
                printf("[Lobby] 捨てたパケット 印違い=%u 送り直し=%u 古い=%u 形違い=%u\n",
                    dropped.badTag, dropped.replay, dropped.tooOld, dropped.malformed);
                char text[160];
                std::snprintf(text, sizeof(text), "ほどけずに捨てたパケット 印違い=%u 送り直し=%u 古い=%u 形違い=%u",
                    dropped.badTag, dropped.replay, dropped.tooOld, dropped.malformed);
                admin.SendEvent(1, "dropped_packets", text);   // 管理ページの「攻撃の兆し」
                dropped = SecureDropStats{};
            }
            fflush(stdout);

            // ランクサーバーへ（管理ページ）
            AdminLobbyMetrics am{};
            am.loopHz = (float)(statLoops / sec);
            am.clients = (uint16_t)clients.size();
            am.mmConnected = mm.Link().IsOpen() ? 1 : 0;
            for (const auto& c : clients)
                if (c.ticketId != 0 && (int)c.mode < AdminLobbyMetrics::MODES) ++am.queued[(int)c.mode];
            am.matched = (uint16_t)statMatched;
            for (int i = 0; i < AdminLobbyMetrics::REASONS; ++i) am.rejected[i] = g_rejects[i];
            am.waitCount = (uint8_t)statWaits.size();
            for (size_t i = 0; i < statWaits.size(); ++i) am.waitMs[i] = statWaits[i];
            admin.SendMetrics(am, now);
            std::fill(std::begin(g_rejects), std::end(g_rejects), (uint16_t)0);
            statWaits.clear();

            statLast = clk::now();
            statLoops = 0; statMatched = 0; statRejected = 0;
        }

        // クライアント（ENet）かマッチメイカーから何か届くまで眠る。最長 50ms。
        // ENet の再送や生存確認は、起きたときの enet_host_service がまとめて片付ける
        TcpLink::WaitReadable({ (TcpLink::Socket)host->socket, mm.Link().Handle() }, TcpLink::WAIT_MAX_MS);
    }

    // 停止の合図。繋いでいる全員に「再起動します」を付けて切る。並んでいた人のクライアントは
    // 繋ぎ直して並び直す（その人たちの券は、このロビーが外れたときにマッチメイカーが捨てる）
    std::cout << "[Lobby] 停止の合図を受けました。" << clients.size() << " 人に切断を伝えて終了します\n";
    for (auto& c : clients) enet_peer_disconnect(c.peer, LOBBY_BYE_RESTART);
    // 切断の知らせが届くのを少し待つ。全員から返事が来れば、すぐ終える
    const double byeUntilMs = NowMs() + 1000.0;
    ENetEvent bye{};
    while (host->connectedPeers > 0 && NowMs() < byeUntilMs)
    {
        while (enet_host_service(host, &bye, 10) > 0)
            if (bye.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(bye.packet);
    }
    mm.Link().Close();

    admin.SendBye(NowMs());   // 管理ページに「落ちた」ではなく「止めた」と出す

    enet_host_destroy(host);
    enet_deinitialize();
    std::cout << "[Lobby] 終了しました\n";
    return 0;
}
