#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include "Net/SecureChannel.h"   // libsodium（Windows で静的ライブラリを使う決まりもここ）

/**
 * @file Migrate.h
 * @brief 外向きの住所が変わったときの引っ越し（N3、設計書 8節）。ENet の接続を切らずに、サーバーが覚えている
 *        相手の住所（ENet の peer->address）だけを新しい住所に書き換える。
 *        QUIC の「接続の引っ越し」と「経路の確認」（RFC 9000 の 8.2節・9節）と同じ考え方。
 *
 *        1. 申し出（クライアント → サーバー）：セッション ID・席・番号に、引っ越し用の鍵で印を付けて新しい住所から送る
 *        2. 問い（サーバー → 新しい住所）：印と番号が合えば、ランダムな 16B を新しい住所へ送る
 *        3. 答え（クライアント → サーバー）：問いの 16B に印を付けて返す。問いを送った住所から届いたら住所を書き換える
 *
 *        申し出の印が合っても、すぐには書き換えない。盗み見た申し出を、送り元を偽って送り直されると、
 *        試合の通信を関係ない相手へ流せてしまうため（QUIC と同じ理由）。
 *        どれも ENet の外の UDP で、ENet の口から送る。サーバーは ENet が読む前に見分ける（大きさと印と版がちょうど合うものだけ）。
 *        通信の版には関わらない（古いサーバーは知らない UDP として捨て、クライアントは3秒で A2 の再接続へ進む）。
 *        鍵は S の握手で作った行き用と帰り用の鍵から作る（SecureChannel::MigrateKey）。ENet につなぐ部分は Net/MigrateEnet.h。
 *
 *        クライアントは、試合中にサーバーから ENet の返事が1秒届かない・ネットワークが変わった・中継を開き直したときに始める。
 *        返事が戻ったら終わり、3秒で戻らなければ接続を切って A2 の再接続へ進む（StepMigrateClient）。
 */

static constexpr uint16_t MIGRATE_VERSION = 1;
static constexpr size_t   MIGRATE_KEY_BYTES = crypto_auth_KEYBYTES;   ///< 印の鍵 32B
static constexpr size_t   MIGRATE_MAC_BYTES = crypto_auth_BYTES;      ///< 印 32B（HMAC-SHA-512-256）
static constexpr size_t   MIGRATE_CHALLENGE_BYTES = 16;
/// @brief 問いの有効な時間。クライアントが申し出を送り直すのも3秒まで（過ぎたら A2 の再接続へ）
static constexpr double   MIGRATE_PROBE_MS = 3000.0;

#pragma pack(push, 1)
/// @brief 申し出（クライアント → サーバー）。新しい住所から 250ms ごとに送る
struct MigrateRequestPacket
{
    char     magic[4] = { 'F', 'A', 'M', 'Q' };
    uint16_t version = MIGRATE_VERSION;
    uint8_t  slot = 0;                       ///< 席（GameStart の playerID と同じ）
    uint8_t  reserved = 0;
    uint64_t sessionID = 0;
    uint64_t counter = 0;                    ///< 送るたびに増える番号（1から）。サーバーは使った番号以下を断る
    uint8_t  mac[MIGRATE_MAC_BYTES] = {};    ///< ここより前の全部への印
};

/// @brief 問い（サーバー → 新しい住所）
struct MigrateChallengePacket
{
    char     magic[4] = { 'F', 'A', 'M', 'C' };
    uint16_t version = MIGRATE_VERSION;
    uint8_t  slot = 0;
    uint8_t  reserved = 0;
    uint64_t sessionID = 0;
    uint8_t  challenge[MIGRATE_CHALLENGE_BYTES] = {};   ///< ランダムな 16B
};

/// @brief 答え（クライアント → サーバー）
struct MigrateResponsePacket
{
    char     magic[4] = { 'F', 'A', 'M', 'R' };
    uint16_t version = MIGRATE_VERSION;
    uint8_t  slot = 0;
    uint8_t  reserved = 0;
    uint64_t sessionID = 0;
    uint8_t  challenge[MIGRATE_CHALLENGE_BYTES] = {};   ///< 問いの 16B をそのまま
    uint8_t  mac[MIGRATE_MAC_BYTES] = {};
};
#pragma pack(pop)

static_assert(sizeof(MigrateRequestPacket) == 56, "申し出は 56B");
static_assert(sizeof(MigrateChallengePacket) == 32, "問いは 32B");
static_assert(sizeof(MigrateResponsePacket) == 64, "答えは 64B");
// 送り元を偽った申し出で、大きな返事を他人へ送らせない
static_assert(sizeof(MigrateChallengePacket) <= sizeof(MigrateRequestPacket), "問いは申し出より大きくしない");

/// @brief 引っ越しのパケットの種類
enum class MigrateKind : uint8_t { None, Request, Challenge, Response };

/// @brief 届いた UDP が引っ越しのパケットか（大きさと印と版がちょうど合うものだけ。ほかは ENet に渡す）
inline MigrateKind ClassifyMigrate(const void* data, size_t size)
{
    if (size < 6) return MigrateKind::None;
    const uint8_t* d = (const uint8_t*)data;
    if (d[0] != 'F' || d[1] != 'A' || d[2] != 'M') return MigrateKind::None;
    uint16_t version = 0;
    std::memcpy(&version, d + 4, sizeof(version));
    if (version != MIGRATE_VERSION) return MigrateKind::None;
    switch (d[3])
    {
    case 'Q': return size == sizeof(MigrateRequestPacket) ? MigrateKind::Request : MigrateKind::None;
    case 'C': return size == sizeof(MigrateChallengePacket) ? MigrateKind::Challenge : MigrateKind::None;
    case 'R': return size == sizeof(MigrateResponsePacket) ? MigrateKind::Response : MigrateKind::None;
    default:  return MigrateKind::None;
    }
}

/// @brief 印を付ける。印は mac より前の全部（種類の印・版・席・セッション ID・番号か問い）に付けるので、
///        申し出の印を答えに使い回すことはできない
template <class P> inline void SignMigrate(P& p, const uint8_t* key)
{
    crypto_auth(p.mac, (const uint8_t*)&p, offsetof(P, mac), key);
}

/// @brief 印を確かめる
template <class P> inline bool VerifyMigrate(const P& p, const uint8_t* key)
{
    return crypto_auth_verify(p.mac, (const uint8_t*)&p, offsetof(P, mac), key) == 0;
}

/// @brief 申し出を作る（クライアント）
inline MigrateRequestPacket MakeMigrateRequest(uint64_t sessionID, uint8_t slot, uint64_t counter, const uint8_t* key)
{
    MigrateRequestPacket p;
    p.slot = slot;
    p.sessionID = sessionID;
    p.counter = counter;
    SignMigrate(p, key);
    return p;
}

/// @brief 問いへの答えを作る（クライアント）
inline MigrateResponsePacket MakeMigrateResponse(const MigrateChallengePacket& c, const uint8_t* key)
{
    MigrateResponsePacket p;
    p.slot = c.slot;
    p.sessionID = c.sessionID;
    std::memcpy(p.challenge, c.challenge, sizeof(p.challenge));
    SignMigrate(p, key);
    return p;
}

// ===== サーバー =====

/// @brief サーバーが申し出・答えをどう扱ったか
enum class MigrateVerdict : uint8_t
{
    SendChallenge,   ///< 申し出が正しく、住所が変わっていた。問いを新しい住所へ送る
    SameAddress,     ///< 申し出は正しいが、住所は変わっていない（ただの途切れ）。送り直しの待ちだけ縮める
    Switch,          ///< 答えが合った。住所を書き換える
    BadMac,          ///< 印が合わない（握手の前の接続も含む）
    OldCounter,      ///< 使った番号以下（送り直し）
    NoProbe,         ///< 問いを送っていない（または済んだ）のに答えが来た
    Expired,         ///< 問いの期限が切れていた
    WrongAddress,    ///< 問いを送った住所と違う所から答えが来た
    WrongChallenge,  ///< 問いの中身が違う
};

/// @brief 引っ越しの受け口の、接続1つぶんの状態（サーバー）。握手が済んだら鍵を入れ、接続が変わったら Reset する
struct MigratePeerState
{
    bool     ready = false;                             ///< 鍵がある（握手が済んだ）
    uint8_t  key[MIGRATE_KEY_BYTES] = {};
    uint64_t lastCounter = 0;                           ///< 使った番号の一番大きいもの（0 = まだ）
    bool     probing = false;                           ///< 問いを送って答えを待っている
    uint32_t probeHost = 0;                             ///< 問いを送った住所（ENetAddress と同じ並び）
    uint16_t probePort = 0;
    uint8_t  challenge[MIGRATE_CHALLENGE_BYTES] = {};
    uint64_t probeCounter = 0;                          ///< 問いのもとになった申し出の番号（答えが合ったら使った扱い）
    double   probeUntilMs = 0.0;

    /// @brief 鍵を消して、握手の前に戻す
    void Reset()
    {
        sodium_memzero(key, sizeof(key));
        *this = MigratePeerState{};
    }
};

/**
 * @brief 申し出を受ける。SendChallenge なら out に問いを作る（呼ぶ側が新しい住所へ送る）
 * @param fromHost,fromPort  申し出が届いた住所
 * @param curHost,curPort    今サーバーが覚えている住所（ENet の peer->address）
 */
inline MigrateVerdict OnMigrateRequest(MigratePeerState& st, const MigrateRequestPacket& p,
    uint32_t fromHost, uint16_t fromPort, uint32_t curHost, uint16_t curPort, double nowMs,
    MigrateChallengePacket& out)
{
    if (!st.ready || !VerifyMigrate(p, st.key)) return MigrateVerdict::BadMac;
    if (p.counter <= st.lastCounter) return MigrateVerdict::OldCounter;
    if (fromHost == curHost && fromPort == curPort)
    {
        // 住所は変わっていない。この番号は使った扱いにする（同じ申し出の送り直しで、何度も縮めさせない）
        st.lastCounter = p.counter;
        st.probing = false;
        return MigrateVerdict::SameAddress;
    }
    // 同じ住所への問いがまだ生きていれば、同じ問いを送り直す（250ms ごとの申し出と答えが行き違っても合うように）
    const bool sameProbe = st.probing && st.probeHost == fromHost && st.probePort == fromPort && nowMs < st.probeUntilMs;
    if (!sameProbe)
    {
        st.probing = true;
        st.probeHost = fromHost;
        st.probePort = fromPort;
        randombytes_buf(st.challenge, sizeof(st.challenge));
        st.probeCounter = 0;
        st.probeUntilMs = nowMs + MIGRATE_PROBE_MS;
    }
    if (p.counter > st.probeCounter) st.probeCounter = p.counter;

    out = MigrateChallengePacket{};
    out.slot = p.slot;
    out.sessionID = p.sessionID;
    std::memcpy(out.challenge, st.challenge, sizeof(out.challenge));
    return MigrateVerdict::SendChallenge;
}

/**
 * @brief 答えを受ける。Switch なら、呼ぶ側が住所を fromHost:fromPort（問いを送った住所）に書き換える
 */
inline MigrateVerdict OnMigrateResponse(MigratePeerState& st, const MigrateResponsePacket& p,
    uint32_t fromHost, uint16_t fromPort, double nowMs)
{
    if (!st.ready || !VerifyMigrate(p, st.key)) return MigrateVerdict::BadMac;
    if (!st.probing) return MigrateVerdict::NoProbe;
    if (nowMs >= st.probeUntilMs)
    {
        st.probing = false;
        return MigrateVerdict::Expired;
    }
    if (fromHost != st.probeHost || fromPort != st.probePort) return MigrateVerdict::WrongAddress;
    if (sodium_memcmp(p.challenge, st.challenge, sizeof(st.challenge)) != 0) return MigrateVerdict::WrongChallenge;
    // 済んだ。もとの申し出の送り直しで、もう一度引っ越させない
    st.lastCounter = st.probeCounter;
    st.probing = false;
    return MigrateVerdict::Switch;
}

/// @brief 引っ越しの数（サーバーが1秒ごとにまとめてログに出す。済んだ引っ越しは1件ずつ出す）
struct MigrateStats
{
    uint32_t sameAddress = 0;   ///< 住所が同じだった申し出（送り直しの待ちだけ縮めた）
    uint32_t unknownSeat = 0;   ///< 知らないセッション・席
    uint32_t badMac = 0;
    uint32_t oldCounter = 0;
    uint32_t badAnswer = 0;     ///< 問いを送っていない・期限切れ・住所違い・問い違い
    uint32_t overLimit = 0;     ///< 1秒の上限を超えて捨てた

    void Count(MigrateVerdict v)
    {
        switch (v)
        {
        case MigrateVerdict::SameAddress: ++sameAddress; break;
        case MigrateVerdict::BadMac:      ++badMac; break;
        case MigrateVerdict::OldCounter:  ++oldCounter; break;
        case MigrateVerdict::NoProbe:
        case MigrateVerdict::Expired:
        case MigrateVerdict::WrongAddress:
        case MigrateVerdict::WrongChallenge: ++badAnswer; break;
        default: break;
        }
    }
    bool Any() const { return sameAddress + unknownSeat + badMac + oldCounter + badAnswer + overLimit > 0; }
};

// ===== クライアント =====

/// @brief サーバーから ENet の返事がこれだけ届かなければ、引っ越しを始める。
///        ENet は返事が 0.5 秒無ければ ping を送るので、つながっていれば 0.5 秒＋RTT ほどで必ず届く
static constexpr double MIGRATE_SILENCE_MS = 1000.0;
/// @brief 申し出を送り直す間隔
static constexpr double MIGRATE_RESEND_MS = 250.0;
/// @brief 引っ越しの間に試合のパケットが届いたら、送り直しの待ちを縮める。その間隔の下限（毎フレーム送り直させない）
static constexpr double MIGRATE_KICK_MS = 200.0;

/// @brief クライアントの引っ越しの状態。時刻と「ENet の返事が最後に届いた時刻」だけで進める（ENet につなぐのは Net/MigrateEnet.h）
struct MigrateClientState
{
    bool     ready = false;                 ///< 鍵と席がある（試合が始まった）
    uint8_t  key[MIGRATE_KEY_BYTES] = {};
    uint64_t sessionID = 0;
    uint8_t  slot = 0;
    uint64_t counter = 0;                   ///< 最後に送った申し出の番号
    bool     active = false;                ///< 引っ越しの途中
    bool     requested = false;             ///< 返事が止まる前でも確かめてほしい（ネットワークが変わった・中継を開き直した）
    bool     received = false;              ///< 前の Step から、試合のパケットが届いた
    double   startMs = 0.0;
    double   ackAtStartMs = 0.0;            ///< 始めたときの「ENet の返事が最後に届いた時刻」
    double   lastSendMs = 0.0;
    double   lastKickMs = 0.0;

    /// @brief 試合が始まった（GameStart・ResumeSession）。握手で作った鍵と、自分の席を覚える
    void Begin(const uint8_t* k, uint64_t sid, uint8_t s)
    {
        Reset();
        std::memcpy(key, k, sizeof(key));
        sessionID = sid;
        slot = s;
        ready = true;
    }

    /// @brief 鍵を消して、試合の前に戻す（切れた・つなぎ直した）
    void Reset()
    {
        sodium_memzero(key, sizeof(key));
        *this = MigrateClientState{};
    }
};

/// @brief Step で、呼ぶ側がすること
struct MigrateClientActions
{
    bool started = false;       ///< 引っ越しを始めた
    bool byRequest = false;     ///< 頼まれて始めた（返事が止まる前。中継を開き直した・ネットワークが変わった）
    bool sendRequest = false;   ///< request を送る
    bool kick = false;          ///< 送り直しの待ちを縮める
    bool recovered = false;     ///< 通信が戻った（終わり）
    bool gaveUp = false;        ///< 3秒で戻らない。呼ぶ側は接続を切って A2 の再接続へ進む
    MigrateRequestPacket request;
};

/**
 * @brief 引っ越しを1回分進める（毎フレーム、ENet を回した後で呼ぶ）
 * @param lastAckMs  ENet の返事が最後に届いた時刻（ENet の peer->lastReceiveTime。nowMs と同じ時計）
 */
inline MigrateClientActions StepMigrateClient(MigrateClientState& st, double nowMs, double lastAckMs)
{
    MigrateClientActions a;
    if (!st.ready) return a;
    if (!st.active)
    {
        st.received = false;
        if (!st.requested && nowMs - lastAckMs < MIGRATE_SILENCE_MS) return a;
        st.active = true;
        st.startMs = nowMs;
        st.ackAtStartMs = lastAckMs;
        st.lastSendMs = nowMs - MIGRATE_RESEND_MS;   // すぐ1つ目を送る
        st.lastKickMs = nowMs - MIGRATE_KICK_MS;
        a.started = true;
        a.byRequest = st.requested;
    }
    // 引っ越しの途中に頼まれた分（中継を開き直した など）は、今の引っ越しで足りる。申し出は 250ms ごとに今の道で送り直す
    st.requested = false;
    // 始めた後に ENet の返事が届いた＝サーバーがこちらのパケットを受けている。止まっていた分をすぐ送り直して終わる
    if (lastAckMs > st.ackAtStartMs)
    {
        st.active = false;
        a.kick = true;
        a.recovered = true;
        return a;
    }
    if (nowMs - st.startMs >= MIGRATE_PROBE_MS)
    {
        st.active = false;
        a.gaveUp = true;
        return a;
    }
    if (nowMs - st.lastSendMs >= MIGRATE_RESEND_MS)
    {
        st.lastSendMs = nowMs;
        a.request = MakeMigrateRequest(st.sessionID, st.slot, ++st.counter, st.key);
        a.sendRequest = true;
    }
    // 試合のパケットが届いた＝サーバーが新しい住所へ送り始めた（住所が同じだったときも、サーバーが送り直しを縮める）。
    // こちらの送り直しの待ちも縮めると、ENet の返事が早く届いて終われる
    if (st.received && nowMs - st.lastKickMs >= MIGRATE_KICK_MS)
    {
        st.lastKickMs = nowMs;
        a.kick = true;
    }
    st.received = false;
    return a;
}

/// @brief 問いへの答えを作る。自分あての問いで、引っ越しの途中のときだけ true
inline bool AnswerMigrateChallenge(const MigrateClientState& st, const MigrateChallengePacket& c, MigrateResponsePacket& out)
{
    if (!st.ready || !st.active || c.sessionID != st.sessionID || c.slot != st.slot) return false;
    out = MakeMigrateResponse(c, st.key);
    return true;
}
