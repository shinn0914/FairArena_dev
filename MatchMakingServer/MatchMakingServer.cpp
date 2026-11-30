/**
 * @file MatchMakingServer.cpp
 * @brief マッチメイカーのエントリーポイント。Linux 対応版。
 *        クライアントとは直接話さない（入口はロビー＝LobbyServer）。開くのは中の連絡口 127.0.0.1:7790 だけ。
 *
 *        ・ロビーから並び券を受け、版とモードが同じ人を並んだ順に組み合わせる（待ち行列は TicketQueue）
 *        ・ゲームサーバーは名乗り出て、毎秒空き状況を知らせる（登録簿）
 *        ・組めたら、いちばん空いているゲームサーバーを選んで予約を送る。返事は待たずにループを回す
 *        ・予約が通ったら、ロビーへ Matched（席の鍵とゲームサーバーの住所）を1人1通送る。
 *          断られたら別のゲームサーバーで予約し直す
 *        ・置き場所が見つからないまま 10 秒たったら、ロビーへ TicketFailed（サーバーなし）を送る
 *        ・exe の隣に maintenance.flag があるあいだは受付停止（並んでいる券にも新しい券にも
 *          TicketFailed（メンテナンス）を返す。置き場所を探している組は、そのまま始める）
 *        ・停止の合図ですぐ終わる。待ち行列と登録簿は、ロビーの出し直しとゲームサーバーの名乗り直しで戻る
 *        ・何も届かない間は眠る（最長 50ms）。届いたらすぐ起きる
 */
#include "Link/TcpLink.h"
#include "Link/AdminLink.h"
#include "Link/StopSignal.h"
#include <iostream>
#include <vector>
#include <thread>
#include <atomic>
#include <cstring>
#include <algorithm>   // std::remove_if を使う
#include <chrono>      // 計測用
#include <cstdio>      // printf と fflush を使う
#include <cstdlib>     // std::abort
#include <random>
#include <memory>
#include <string>
#include <filesystem>
#include "Net/MatchPackets.h"     // REJECT_*（TicketFailed の理由）
#include "Link/ServiceMessages.h"
#ifdef _WIN32
#include <bcrypt.h>               // BCryptGenRandom（windows.h は TcpLink.h が読んでいる）
#pragma comment(lib, "bcrypt.lib")
#else
#include <sys/random.h>           // getrandom
#include <cerrno>
#endif

 /// @brief セッション用トークン（席の鍵、256bit）を作る。OS の暗号用の乱数で埋める。
 ///        mt19937 などの擬似乱数は、出た値から続きを予測できるので使わない（席の乗っ取りを防ぐ）。
 ///        乱数が取れなければ止める。予測できる鍵で試合を始めるよりよい
static void MakeToken(uint8_t(&out)[SESSION_TOKEN_BYTES])
{
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, out, (ULONG)sizeof(out), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) return;   // 0 は成功
#else
    size_t got = 0;
    while (got < sizeof(out))
    {
        ssize_t n = getrandom(out + got, sizeof(out) - got, 0);
        if (n > 0) { got += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    if (got == sizeof(out)) return;
#endif
    std::cerr << "[MatchmakingServer] 暗号用の乱数が取れません。止めます\n";
    std::abort();
}

/// @brief 置き場所が見つからないまま、これだけ待ったら断る。ゲームサーバーが落ちてから
///        systemd が起動し直し、名乗り出るまでの数秒は「探しています」の中に収める
static constexpr double PLACE_GIVEUP_MS = 10000.0;

/// @brief 予約の返事を待つ上限。過ぎたら別のゲームサーバーで予約し直す
static constexpr double RESERVE_TIMEOUT_MS = 2000.0;

/// @brief 断られたゲームサーバーにもう一度頼むまでの間隔（満員が空くこともある）
static constexpr double RETRY_TRIED_MS = 1000.0;

/// @brief セッション ID の上位32bit。起動した時刻（秒）を入れ、マッチメイカーを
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

/// @brief 今の UNIX ミリ秒（ランクサーバーへの組んだ知らせ・終わりの知らせの時刻。B2c）
static int64_t UnixMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

/**
 * @struct TicketKey
 * @brief 並び券の見分け方。ロビーの名札＋ロビーが振った券番号。
 *        マッチメイカーが振る番号は使わない（再起動すると変わるため）。
 */
struct TicketKey
{
    uint64_t lobby = 0;   ///< ロビーの名札（SvcLobbyRegister::instanceId）
    uint32_t id = 0;      ///< ロビーが振った券番号
    bool operator==(const TicketKey& o) const { return lobby == o.lobby && id == o.id; }
};

/**
 * @struct Ticket
 * @brief 並び券1枚（1人分）。
 */
struct Ticket
{
    TicketKey key;
    uint16_t  clientVersion = 0;
    GameMode  mode = GameMode::Duel;
    bool      placing = false;   ///< 組み合わせ済みで置き場所を探している。新しい組には入れない
    int       rating = 0;        ///< 内部レート。今は使わない（ランクの段階でロビーから受け取り、SeatPlanner が使う）
    // 参加券のアカウント（版3、B2c）。ゲストは accountId が 0 で、ほかも 0
    int64_t   accountId = 0;
    uint8_t   flags = 0;         ///< SVC_TICKET_TEST
    float     mu = 0.0f, sigma = 0.0f;   ///< 強さ（強さによる組み合わせ、B2e で使う）
    char      name[PLAYER_NAME_MAX] = {};
};

/**
 * @struct TicketGroup
 * @brief 組み合わせ1つ分。席の順番は SeatPlanner が決める（それまでは並んだ順）。
 */
struct TicketGroup
{
    uint16_t  clientVersion = 0;
    GameMode  mode = GameMode::Duel;
    int       seats = 0;
    TicketKey keys[MAX_PLAYERS];
};

/**
 * @class TicketQueue
 * @brief 待ち行列。券を並んだ順に持つ。
 *        券の置き場をマッチメイカーの外（Redis・SQLite など）へ移すときは、このクラスの中身だけを変える。
 */
class TicketQueue
{
public:
    /// @brief 足す。同じ券が既にあれば何もしない（つながり直したロビーの出し直し）
    /// @return 新しく足したら true
    bool Add(const Ticket& t)
    {
        if (Find(t.key)) return false;
        tickets.push_back(t);
        return true;
    }

    /// @brief 取り除く（取り消し・組み合わせの完了・断ったとき）
    bool Remove(const TicketKey& k)
    {
        auto it = std::find_if(tickets.begin(), tickets.end(),
            [&](const Ticket& t) { return t.key == k; });
        if (it == tickets.end()) return false;
        tickets.erase(it);
        return true;
    }

    const Ticket* Find(const TicketKey& k) const
    {
        for (const auto& t : tickets) if (t.key == k) return &t;
        return nullptr;
    }

    /// @brief 組み合わせを取り消して、並んでいる状態に戻す（並んだ順番はそのまま）
    void Unplace(const TicketKey& k)
    {
        for (auto& t : tickets) if (t.key == k) t.placing = false;
    }

    /// @brief そのロビーの券をすべて捨てる（ロビーが外れた）
    /// @return 捨てた枚数
    size_t DropLobby(uint64_t lobby)
    {
        size_t before = tickets.size();
        tickets.erase(std::remove_if(tickets.begin(), tickets.end(),
            [&](const Ticket& t) { return t.key.lobby == lobby; }), tickets.end());
        return before - tickets.size();
    }

    /// @brief 置き場所を探していない券をすべて取り出す（受付停止）
    std::vector<Ticket> TakeWaiting()
    {
        std::vector<Ticket> out;
        for (const auto& t : tickets) if (!t.placing) out.push_back(t);
        tickets.erase(std::remove_if(tickets.begin(), tickets.end(),
            [](const Ticket& t) { return !t.placing; }), tickets.end());
        return out;
    }

    /// @brief 並んだ順に、版とモードが同じ券をモードの人数ずつ組にする。組にした券は placing になる
    std::vector<TicketGroup> MakeGroups()
    {
        std::vector<TicketGroup> groups;
        for (size_t i = 0; i < tickets.size(); ++i)
        {
            const Ticket& head = tickets[i];
            if (head.placing) continue;

            // この券から後ろへ、同じ版・同じモードの券を人数分集める
            const int seats = RuleOf(head.mode).players;
            Ticket* pick[MAX_PLAYERS] = {};
            int n = 0;
            for (size_t j = i; j < tickets.size() && n < seats; ++j)
            {
                Ticket& t = tickets[j];
                if (t.placing || t.clientVersion != head.clientVersion || t.mode != head.mode) continue;
                pick[n++] = &t;
            }
            if (n < seats) continue;   // まだそろわない

            TicketGroup g;
            g.clientVersion = head.clientVersion;
            g.mode = head.mode;
            g.seats = seats;
            for (int s = 0; s < seats; ++s)
            {
                pick[s]->placing = true;
                g.keys[s] = pick[s]->key;
            }
            groups.push_back(g);
        }
        return groups;
    }

    size_t Size() const { return tickets.size(); }

    size_t Waiting() const
    {
        size_t n = 0;
        for (const auto& t : tickets) if (!t.placing) ++n;
        return n;
    }

private:
    std::vector<Ticket> tickets;   ///< 並んだ順
};

/**
 * @class SeatPlanner
 * @brief 組にした券を席へ割り振る。席の番号でチームが決まる（TeamOf：2対2 なら席0と2、席1と3）。
 *        今はランダム。後で内部レート（ランク）で釣り合うように組むときは、
 *        券の rating を見る別の SeatPlanner に差し替える（step2c）。
 */
class SeatPlanner
{
public:
    virtual ~SeatPlanner() = default;
    virtual void Assign(TicketGroup& g) = 0;
};

/// @brief 席をランダムに並べ替える。1対1 ではどちら側から出るか、2対2 では誰と組むかが毎回変わる
class RandomSeats : public SeatPlanner
{
public:
    void Assign(TicketGroup& g) override { std::shuffle(g.keys, g.keys + g.seats, rng); }

private:
    std::mt19937 rng{ std::random_device{}() };
};

/**
 * @struct GameServerEntry
 * @brief 登録簿の1行（DB 設計図の SERVER 表にあたる）。
 */
struct GameServerEntry
{
    bool     registered = false;   ///< Register を受け付けた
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
    bool     loadSeen = false;     ///< Load を1回でも受け取った（accepting が本物の値になった）
    float    loopHz = 0.0f, workAvgMs = 0.0f, kbOut = 0.0f;
    uint16_t acceptedSinceLoad = 0;   ///< 予約が通ったが、まだ Load の数に出ていない分
};

/**
 * @struct LobbyEntry
 * @brief ロビー1台。
 */
struct LobbyEntry
{
    bool     registered = false;   ///< 名札を受け取った
    uint64_t instanceId = 0;       ///< 名札
};

/**
 * @struct LinkEntry
 * @brief 中の接続1本。Hello で役割が決まり、gs か lobby のどちらかを使う。
 */
struct LinkEntry
{
    std::unique_ptr<TcpLink::Conn> link;
    bool     helloOk = false;      ///< 版を確かめた
    LinkRole role = LinkRole::GameServer;
    bool     dead = false;         ///< 切れた。ループの最後にまとめて消す
    double   lastPingMs = 0.0;
    GameServerEntry gs;            ///< role == GameServer のとき
    LobbyEntry      lobby;         ///< role == Lobby のとき
};

/**
 * @struct Placement
 * @brief 組み合わせはできたが、まだ置き場所（ゲームサーバー）が決まっていない試合。
 */
struct Placement
{
    uint64_t  sessionID = 0;
    uint16_t  clientVersion = 0;
    GameMode  mode = GameMode::Duel;
    int       seats = 0;
    TicketKey tickets[MAX_PLAYERS];        ///< 席ごとの並び券
    uint8_t   tokens[MAX_PLAYERS][SESSION_TOKEN_BYTES] = {};   ///< 席ごとの鍵
    uint16_t  serverId = 0;                ///< 予約を送って返事待ちのゲームサーバー（0 = 送っていない）
    double    sentMs = 0.0;
    double    firstMs = 0.0;               ///< 組み合わせができた時刻（ここから 10 秒で断る）
    std::vector<uint16_t> tried;           ///< 断られた・返事が無かったゲームサーバー
    double    triedResetMs = 0.0;
    bool      done = false;                ///< 送り終えた・断った。ループの最後にまとめて消す
};

/// @brief 版ごとに、最初に名乗り出たゲームサーバーの決定論のハッシュ
struct ExpectedHash { uint16_t version; uint32_t hash; };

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

/// @brief 名札をログ用の16桁の16進にする
static std::string Hex64(uint64_t v)
{
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llX", (unsigned long long)v);
    return buf;
}

int main()
{
#ifdef _WIN32
    // ログは UTF-8（/utf-8 でビルド）。Windows のコンソールの既定は CP932 なので合わせる。
    // Linux（EC2）は最初から UTF-8
    SetConsoleOutputCP(CP_UTF8);
#endif
    StopSignal::Install();
    if (!TcpLink::Startup())
    {
        std::cerr << "[MatchmakingServer] ソケットの初期化に失敗しました\n";
        return 1;
    }

    // ロビーとゲームサーバーからの常時接続を受ける口（127.0.0.1 だけ）
    TcpLink::Listener listener;
    if (!listener.Open(MATCHMAKER_LINK_PORT))
    {
        std::cerr << "[MatchmakingServer] 中の連絡口（TCP " << MATCHMAKER_LINK_PORT << "）を開けません\n";
        TcpLink::Cleanup();
        return 1;
    }

    // セッション ID の上位に、起動した時刻（秒）を入れる
    g_sessionEpoch = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() & 0xFFFFFFFFu;

    const std::filesystem::path flagPath = MaintenanceFlagPath();

    std::cout << "[MatchmakingServer] 起動完了 中の連絡口: 127.0.0.1:" << MATCHMAKER_LINK_PORT
        << " (内部の版 v" << INTERNAL_VERSION << ")\n";
    std::cout << "[MatchmakingServer] 受付停止の印: " << flagPath.u8string() << "\n";

    // ランクサーバーへ毎秒の数字を送る（管理ページ）。つながらなくても組み合わせには関係しない
    AdminLink admin;
    admin.Configure("[MatchmakingServer]", ServiceKind::MatchMaker, MATCHMAKER_LINK_PORT, 0, INTERNAL_VERSION, 0,
        __DATE__ " " __TIME__);

    std::vector<LinkEntry>    links;
    TicketQueue               queue;
    std::unique_ptr<SeatPlanner> seatPlanner = std::make_unique<RandomSeats>();   ///< 席の割り振り（差し替えられる）
    std::vector<Placement>    placements;
    std::vector<ExpectedHash> expectedHashes;
    uint16_t nextServerId = 1;
    bool     maintenance = false;
    double   lastFlagCheckMs = 0.0;

    // --- 負荷計測 ---
    using clk = std::chrono::steady_clock;
    auto   statLast = clk::now();
    int    statLoops = 0, statMatches = 0, statFailed = 0;

    auto FindServer = [&](uint16_t id) -> LinkEntry* {
        for (auto& e : links)
            if (e.role == LinkRole::GameServer && e.gs.registered && !e.dead && e.gs.id == id) return &e;
        return nullptr;
        };
    // 名札が同じロビーのうち、生きている接続（つながり直した直後は古い接続が残っていることがある）
    auto FindLobby = [&](uint64_t instanceId) -> LinkEntry* {
        for (auto& e : links)
            if (e.role == LinkRole::Lobby && e.lobby.registered && !e.dead
                && e.lobby.instanceId == instanceId) return &e;
        return nullptr;
        };
    // 返事待ちの予約も「使っている」に数える（Load が届くまでの二重割り当てを防ぐ）
    auto Busy = [&](const GameServerEntry& g) -> int {
        int n = g.sessions + g.pending + g.acceptedSinceLoad;
        for (const auto& p : placements) if (!p.done && p.serverId == g.id) ++n;
        return n;
        };
    // 登録済みのゲームサーバーの中に、そのモードを遊べるものがあるか。1 ある、0 無い、
    // -1 は登録済みのゲームサーバーが1台も無い（そのときは置き場所の待ちに任せる）
    auto ModeSupport = [&](GameMode m) -> int {
        bool any = false;
        for (const auto& e : links)
        {
            if (e.role != LinkRole::GameServer || !e.gs.registered || e.dead) continue;
            any = true;
            if (e.gs.modeMask & (1u << (unsigned)m)) return 1;
        }
        return any ? 0 : -1;
        };
    // いちばん空いているゲームサーバー。版・モード・受付中・定員を満たし、断られていない所から選ぶ
    auto PickServer = [&](const Placement& p) -> LinkEntry* {
        LinkEntry* best = nullptr;
        double bestRatio = 2.0;
        for (auto& e : links)
        {
            const GameServerEntry& g = e.gs;
            if (e.role != LinkRole::GameServer || !g.registered || e.dead) continue;
            if (!g.accepting || g.capacity == 0) continue;
            if (g.clientVersion != p.clientVersion) continue;   // 券と同じ版のゲームサーバーだけ
            if ((g.modeMask & (1u << (unsigned)p.mode)) == 0) continue;
            if (std::find(p.tried.begin(), p.tried.end(), g.id) != p.tried.end()) continue;
            int busy = Busy(g);
            if (busy >= g.capacity) continue;
            double ratio = (double)busy / (double)g.capacity;
            if (ratio < bestRatio) { bestRatio = ratio; best = &e; }
        }
        return best;
        };
    // 券の持ち主のロビーへ「断った」を送る。ロビーが外れていれば送らない（ロビーが券を出し直す）
    auto SendFailed = [&](const TicketKey& k, uint8_t reason, double now) {
        if (LinkEntry* l = FindLobby(k.lobby))
        {
            SvcTicketFailed f{};
            f.ticketId = k.id;
            f.reason = reason;
            l->link->SendMsg((uint8_t)SvcType::TicketFailed, f, now);
        }
        };

    // ===== ゲームサーバーからのメッセージ =====
    auto OnGameServer = [&](LinkEntry& e, SvcType t, const uint8_t* body, size_t size, double now) {
        GameServerEntry& g = e.gs;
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
                if (x.hash != g.buildHash) reason = SVC_BAD_HASH;
            }
            if (!known) expectedHashes.push_back({ r.clientVersion, g.buildHash });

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
            g.registered = true;
            g.id = nextServerId++;
            g.clientVersion = r.clientVersion;
            g.gamePort = r.gamePort;
            g.publicHost = r.publicHost;
            g.capacity = r.capacity;
            g.modeMask = r.modeMask;
            ack.accepted = 1; ack.reason = SVC_OK; ack.serverId = g.id;
            e.link->SendMsg((uint8_t)SvcType::RegisterAck, ack, now);
            char hash[16]; std::snprintf(hash, sizeof(hash), "%08X", g.buildHash);
            std::cout << "[MatchmakingServer] ゲームサーバー登録 番号=" << g.id
                << " ポート=" << g.gamePort << " 定員=" << g.capacity
                << " 版=" << g.clientVersion << " ハッシュ=" << hash << "\n";
            break;
        }
        case SvcType::Load:
        {
            if (size < sizeof(SvcLoad)) break;
            SvcLoad ld{}; std::memcpy(&ld, body, sizeof(ld));
            g.sessions = ld.sessions;
            g.pending = ld.pending;
            g.players = ld.players;
            // 受付停止（停止の合図を受けたゲームサーバー）。新しい試合はもう置かない
            bool accepting = (ld.accepting != 0);
            if (g.registered && !accepting && (g.accepting || !g.loadSeen))
                std::cout << "[MatchmakingServer] ゲームサーバーが受付を止めました 番号=" << g.id
                << " ポート=" << g.gamePort << " 残り=" << (g.sessions + g.pending) << "試合\n";
            g.accepting = accepting;
            g.loadSeen = true;
            g.loopHz = ld.loopHz; g.workAvgMs = ld.workAvgMs; g.kbOut = ld.kbOutPerSec;
            g.acceptedSinceLoad = 0;   // 受け付けた予約は、もう pending に数えられている
            break;
        }
        case SvcType::ReserveResult:
        {
            if (size < sizeof(SvcReserveResult)) break;
            SvcReserveResult rr{}; std::memcpy(&rr, body, sizeof(rr));
            Placement* pl = nullptr;
            for (auto& p : placements)
                if (!p.done && p.sessionID == rr.sessionID && p.serverId == g.id) { pl = &p; break; }
            if (!pl) break;   // 取り消した組み合わせの返事。予約はゲームサーバーで期限切れになる

            if (!rr.accepted)
            {
                std::cout << "[MatchmakingServer] 予約を断られました sid=" << rr.sessionID
                    << " 番号=" << g.id << " 理由=" << (int)rr.reason << "\n";
                pl->tried.push_back(g.id);
                pl->serverId = 0;
                break;
            }

            // 予約が通った。ランクサーバーへ組んだ知らせ（席ごとのアカウント）を送る。返事が来るまで持って送り直す（B2c）
            AdminMatchCreated created{};
            created.sessionId = pl->sessionID;
            created.port = g.gamePort;
            created.mode = (uint8_t)pl->mode;
            created.seats = (uint8_t)pl->seats;
            created.createdMs = UnixMs();
            for (int s = 0; s < pl->seats; ++s)
            {
                const Ticket* t = queue.Find(pl->tickets[s]);
                created.seat[s].accountId = t ? t->accountId : 0;
                created.seat[s].team = TeamOf(pl->mode, (uint8_t)s);
                created.seat[s].flags = (t && (t->flags & SVC_TICKET_TEST)) ? LINEUP_TEST : 0;
            }
            admin.SendAcked(AdminType::MatchCreated, created.sessionId, created.port, created);

            // 券の持ち主のロビーへ、このゲームサーバーの住所と席の鍵を渡す
            g.acceptedSinceLoad++;
            for (int s = 0; s < pl->seats; ++s)
            {
                const TicketKey& k = pl->tickets[s];
                LinkEntry* lb = FindLobby(k.lobby);
                // 取り消された人・ロビーが外れた人には送らない。入らなければゲームサーバーが15秒で取り消す
                if (!lb || !queue.Find(k)) continue;
                SvcMatched m{};
                m.ticketId = k.id;
                m.sessionID = pl->sessionID;
                std::memcpy(m.token, pl->tokens[s], SESSION_TOKEN_BYTES);
                m.slot = (uint8_t)s;
                m.gameHost = g.publicHost;   // 0 = ロビーと同じ住所
                m.gamePort = g.gamePort;
                lb->link->SendMsg((uint8_t)SvcType::Matched, m, now);
            }
            for (int s = 0; s < pl->seats; ++s) queue.Remove(pl->tickets[s]);
            ++statMatches;
            std::cout << "[MatchmakingServer] Matched 送信 sessionID=" << pl->sessionID
                << " → 番号=" << g.id << " ポート=" << g.gamePort
                << " (" << (int)((now - pl->firstMs) + 0.5) << "ms)\n";
            pl->done = true;
            break;
        }
        case SvcType::SessionClosed:
        {
            if (size < sizeof(SvcSessionClosed)) break;
            SvcSessionClosed sc{}; std::memcpy(&sc, body, sizeof(sc));
            // すぐ空きに戻す（正しい数は次の Load で上書きされる）
            if (sc.how == CLOSED_FINISHED && g.sessions > 0) g.sessions--;
            if (sc.how == CLOSED_EXPIRED && g.pending > 0) g.pending--;
            // ランクサーバーへ終わりの知らせ（試合中が解ける）。返事が来るまで持って送り直す（B2c）
            AdminMatchClosed closed{};
            closed.sessionId = sc.sessionID;
            closed.port = g.gamePort;
            closed.how = sc.how;
            closed.closedMs = UnixMs();
            admin.SendAcked(AdminType::MatchClosed, closed.sessionId, closed.port, closed);
            break;
        }
        default:
            break;   // Ping など
        }
        };

    // ===== ロビーからのメッセージ =====
    auto OnLobby = [&](LinkEntry& e, SvcType t, const uint8_t* body, size_t size, double now) {
        if (t == SvcType::LobbyRegister)
        {
            if (size < sizeof(SvcLobbyRegister)) return;
            SvcLobbyRegister r{}; std::memcpy(&r, body, sizeof(r));
            // 同じ名札の古い接続が残っていれば、こちらへ引き継ぐ（券は捨てない）
            LinkEntry* old = FindLobby(r.instanceId);
            if (old)
            {
                old->link->Close();
                old->dead = true;
            }
            e.lobby.registered = true;
            e.lobby.instanceId = r.instanceId;
            std::cout << "[MatchmakingServer] ロビー接続 名札=" << Hex64(r.instanceId)
                << (old ? "（前の接続から引き継ぎ）" : "") << "\n";
            return;
        }
        if (!e.lobby.registered) return;   // 名札より前の券は受けない

        switch (t)
        {
        case SvcType::Ticket:
        {
            if (size < sizeof(SvcTicket)) break;
            SvcTicket tk{}; std::memcpy(&tk, body, sizeof(tk));
            TicketKey k{ e.lobby.instanceId, tk.ticketId };
            if ((uint8_t)tk.mode > (uint8_t)GameMode::FreeForAll) { SendFailed(k, REJECT_MODE, now); break; }
            // ゲームサーバーはいるのに、どれもこのモードを遊べない（step2c）。並ばせても組めないので断る。
            // 1台もいないときは断らず、今までどおり置き場所の待ち（最長10秒で NO_SERVER）に任せる
            if (ModeSupport(tk.mode) == 0) { SendFailed(k, REJECT_MODE, now); break; }
            if (maintenance) { SendFailed(k, REJECT_MAINTENANCE, now); break; }
            Ticket ticket;
            ticket.key = k;
            ticket.clientVersion = tk.clientVersion;
            ticket.mode = tk.mode;
            ticket.accountId = tk.accountId;   // 参加券のアカウント（版3、B2c）
            ticket.flags = tk.flags;
            ticket.mu = tk.mu;
            ticket.sigma = tk.sigma;
            std::memcpy(ticket.name, tk.name, sizeof(ticket.name));
            queue.Add(ticket);   // 2回目（出し直し）は何もしない
            break;
        }
        case SvcType::CancelTicket:
        {
            if (size < sizeof(SvcCancelTicket)) break;
            SvcCancelTicket c{}; std::memcpy(&c, body, sizeof(c));
            // 置き場所を探している途中なら、残りの人は下の「誰かが抜けた」で並び直しになる
            queue.Remove({ e.lobby.instanceId, c.ticketId });
            break;
        }
        default:
            break;   // Ping など
        }
        };

    while (!StopSignal::Requested())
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
                if (maintenance) admin.SendEvent(1, "maintenance_on", "受付を止めました（maintenance.flag あり）");
                else admin.SendEvent(0, "maintenance_off", "受付を再開しました");
                if (maintenance)
                {
                    // 並んでいる人にも知らせる。置き場所を探している組み合わせは、そのまま始める
                    for (const auto& t : queue.TakeWaiting()) SendFailed(t.key, REJECT_MAINTENANCE, now);
                }
            }
        }

        // ===== ロビーとゲームサーバー（TCP の常時接続） =====
        for (TcpLink::Socket s; (s = listener.Accept()) != TcpLink::BAD_SOCKET; )
        {
            LinkEntry e;
            e.link = std::make_unique<TcpLink::Conn>();
            e.link->Attach(s, now);
            e.lastPingMs = now;
            links.push_back(std::move(e));
        }

        for (auto& e : links)
        {
            if (e.dead) continue;
            e.link->Poll(now, [&](uint8_t type, const uint8_t* body, size_t size)
                {
                    SvcType t = (SvcType)type;
                    if (!e.helloOk)
                    {
                        // 最初は必ず Hello。版が違う・役割が分からなければ理由を伝えて切る
                        SvcHello h{};
                        bool ok = (t == SvcType::Hello && size >= sizeof(h));
                        if (ok) std::memcpy(&h, body, sizeof(h));
                        uint8_t reason = !ok ? SVC_BAD_MESSAGE
                            : (h.internalVersion != INTERNAL_VERSION) ? SVC_BAD_VERSION
                            : (h.role != LinkRole::GameServer && h.role != LinkRole::Lobby) ? SVC_BAD_MESSAGE
                            : SVC_OK;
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
                        e.role = h.role;
                        e.gs.buildHash = h.buildHash;
                        return;
                    }
                    if (e.role == LinkRole::GameServer) OnGameServer(e, t, body, size, now);
                    else                                OnLobby(e, t, body, size, now);
                });

            // 3秒何も届かない・切れた → 外す
            if (!e.link->IsOpen() || now - e.link->LastRecvMs() > LINK_TIMEOUT_MS)
            {
                if (e.role == LinkRole::GameServer && e.gs.registered)
                    std::cout << "[MatchmakingServer] ゲームサーバーが外れました 番号=" << e.gs.id
                    << " ポート=" << e.gs.gamePort << "\n";
                e.link->Close();
                e.dead = true;
                continue;
            }
            // 生きている知らせ（相手側も3秒で切れたとみなす）
            if (now - e.lastPingMs >= LINK_HEARTBEAT_MS)
            {
                e.lastPingMs = now;
                e.link->Send((uint8_t)SvcType::Ping, nullptr, 0, now);
            }
        }

        for (auto& e : links)
        {
            if (!e.dead) continue;
            // 外れたゲームサーバーに返事待ちの予約があれば、別のゲームサーバーで予約し直す
            if (e.role == LinkRole::GameServer && e.gs.registered)
            {
                for (auto& p : placements)
                    if (!p.done && p.serverId == e.gs.id) { p.tried.push_back(e.gs.id); p.serverId = 0; }
            }
            // 外れたロビーの券を捨てる。同じ名札でつながり直していれば、券はそちらが引き継いでいる
            if (e.role == LinkRole::Lobby && e.lobby.registered && !FindLobby(e.lobby.instanceId))
            {
                size_t n = queue.DropLobby(e.lobby.instanceId);
                std::cout << "[MatchmakingServer] ロビーが外れました 名札=" << Hex64(e.lobby.instanceId)
                    << " 捨てた券=" << n << "\n";
                e.lobby.registered = false;   // 同じ名札の死んだ接続が2本あっても1回だけ
            }
        }
        links.erase(std::remove_if(links.begin(), links.end(),
            [](const LinkEntry& e) { return e.dead; }), links.end());

        // ===== 組み合わせを作る =====
        if (!maintenance)
        {
            for (TicketGroup& g : queue.MakeGroups())
            {
                seatPlanner->Assign(g);   // 席（＝チーム）を決める
                Placement p;
                p.sessionID = NextSessionID();
                p.clientVersion = g.clientVersion;
                p.mode = g.mode;
                p.seats = g.seats;
                p.firstMs = now;
                p.triedResetMs = now;
                for (int s = 0; s < g.seats; ++s)
                {
                    p.tickets[s] = g.keys[s];
                    MakeToken(p.tokens[s]);
                }
                placements.push_back(p);
            }
        }

        // ===== 置き場所を決める（予約は送りっぱなしで、返事は上の Poll で受ける） =====
        for (auto& p : placements)
        {
            if (p.done) continue;

            // 誰かが抜けた（券の取り消し・ロビーが外れた）。残りを待ち行列へ戻す。
            // 送ってある予約はゲームサーバーで期限切れになる
            bool lost = false;
            for (int s = 0; s < p.seats; ++s)
                if (!queue.Find(p.tickets[s])) lost = true;
            if (lost)
            {
                for (int s = 0; s < p.seats; ++s) queue.Unplace(p.tickets[s]);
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

            if (LinkEntry* g = PickServer(p))
            {
                SvcReserve r{};
                r.sessionID = p.sessionID;
                r.mode = p.mode;
                for (int s = 0; s < p.seats; ++s)
                {
                    std::memcpy(r.tokens[s], p.tokens[s], SESSION_TOKEN_BYTES);
                    if (const Ticket* t = queue.Find(p.tickets[s])) std::memcpy(r.names[s], t->name, PLAYER_NAME_MAX);   // 名前の一覧（B2c）
                }
                g->link->SendMsg((uint8_t)SvcType::Reserve, r, now);
                p.serverId = g->gs.id;
                p.sentMs = now;
                continue;
            }

            // 置き場所が無い。10秒は「探しています」のまま待ち、それでも無ければ断る
            if (now - p.firstMs >= PLACE_GIVEUP_MS)
            {
                for (int s = 0; s < p.seats; ++s)
                {
                    SendFailed(p.tickets[s], REJECT_NO_SERVER, now);
                    queue.Remove(p.tickets[s]);
                }
                ++statFailed;
                std::cout << "[MatchmakingServer] 置き場所がありません。断りました sid=" << p.sessionID << "\n";
                p.done = true;
            }
        }
        placements.erase(std::remove_if(placements.begin(), placements.end(),
            [](const Placement& p) { return p.done; }), placements.end());

        // ===== ランクサーバー（つなぐ・切れたかを見る。数字は下の1秒ごとの集計で送る） =====
        admin.Update(now);

        // ===== 1秒ごとの集計 =====
        ++statLoops;
        double sinceMs = std::chrono::duration<double, std::milli>(clk::now() - statLast).count();
        if (sinceMs >= 1000.0)
        {
            double sec = sinceMs / 1000.0;

            // ゲームサーバーごとの「ポート:試合数/定員」。どこに置かれたかが見える。
            // 受付を止めて、試合が終わるのを待っているものには（停止中）を付ける
            std::string list;
            int lobbies = 0, servers = 0;
            for (const auto& e : links)
            {
                if (e.role == LinkRole::Lobby && e.lobby.registered) ++lobbies;
                if (e.role != LinkRole::GameServer || !e.gs.registered) continue;
                ++servers;
                list += " " + std::to_string(e.gs.gamePort) + ":" + std::to_string(Busy(e.gs))
                    + "/" + std::to_string(e.gs.capacity);
                if (e.gs.loadSeen && !e.gs.accepting) list += "(停止中)";
            }
            if (list.empty()) list = " なし";

            printf("[MMSTAT] lobbies=%d tickets=%zu waiting=%zu placing=%zu matches/s=%.1f failed/s=%.1f "
                "loopHz=%.1f maint=%d servers:%s\n",
                lobbies, queue.Size(), queue.Waiting(), placements.size(),
                statMatches / sec, statFailed / sec,
                statLoops / sec, maintenance ? 1 : 0, list.c_str());
            fflush(stdout);

            // ランクサーバーへ（管理ページ）
            AdminMatchMetrics am{};
            am.loopHz = (float)(statLoops / sec);
            am.lobbies = (uint16_t)lobbies;
            am.servers = (uint16_t)servers;
            am.tickets = (uint16_t)queue.Size();
            am.waiting = (uint16_t)queue.Waiting();
            am.placing = (uint16_t)placements.size();
            am.matches = (uint16_t)statMatches;
            am.failed = (uint16_t)statFailed;
            am.maintenance = maintenance ? 1 : 0;
            admin.SendMetrics(am, now);

            statLast = clk::now();
            statLoops = 0; statMatches = 0; statFailed = 0;
        }

        // ロビーかゲームサーバーから何か届く（新しい接続も含む）まで眠る。最長 50ms。
        // 以前は 1ms ずつ眠って毎秒約900回回っていたので、何もしなくても CPU を約2%使っていた
        std::vector<TcpLink::Socket> socks;
        socks.push_back(listener.Handle());
        for (const auto& e : links) socks.push_back(e.link->Handle());
        TcpLink::WaitReadable(socks, TcpLink::WAIT_MAX_MS);
    }

    // 停止の合図。ロビーとゲームサーバーは繋ぎ直して、券と登録を出し直す
    std::cout << "[MatchmakingServer] 停止の合図を受けました。終了します\n";
    admin.SendBye(NowMs());   // 管理ページに「落ちた」ではなく「止めた」と出す
    links.clear();
    listener.Close();
    TcpLink::Cleanup();
    return 0;
}
