#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>

/**
 * @file RelayFrame.h
 * @brief 443番の中継（N2b）の WebSocket の1メッセージの形。RelayServer と、クライアントの中継の橋で使う。
 *        1メッセージ ＝ ポート 2B（大きい桁が先）＋ ENet の UDP の中身そのもの。
 *        クライアント → 中継：ポートは宛先（ロビー 7778・ゲームサーバー 7800〜7805）。
 *        中継 → クライアント：ポートは送り元（どちらの口から ENet へ返すかを決める）。
 *        中身は ENet のパケット（試合の中身は S の暗号化で包まれている）なので、中継は読まずにそのまま運ぶ。
 */
namespace Relay
{
    static constexpr const char* PATH = "/relay";                       ///< nginx が RelayServer へ渡す道
    static constexpr const char* SUBPROTOCOL = "fairarena-relay-1";      ///< WebSocket の副プロトコル（この形の版）
    static constexpr uint16_t    LOCAL_PORT = 7810;                      ///< RelayServer の WebSocket（127.0.0.1 だけ）
    static constexpr size_t      HEADER_SIZE = 2;
    static constexpr size_t      MAX_DATAGRAM = 1400;                    ///< ENet の既定の MTU（1392）に少し余裕
    static constexpr size_t      MAX_MESSAGE = HEADER_SIZE + MAX_DATAGRAM;

    /// @brief 中継してよい宛先か。ロビーとゲームサーバーの口だけ（何でも中継する踏み台にさせない）
    inline bool IsAllowedPort(uint16_t port)
    {
        return port == 7778 || (port >= 7800 && port <= 7805);
    }

    /// @brief ポートと中身を1メッセージにする
    inline std::string Pack(uint16_t port, const void* data, size_t size)
    {
        std::string msg(HEADER_SIZE + size, '\0');
        msg[0] = (char)(port >> 8);
        msg[1] = (char)(port & 0xFF);
        if (size > 0) std::memcpy(&msg[HEADER_SIZE], data, size);
        return msg;
    }

    /// @brief 1メッセージを読む。形が合わなければ false（短すぎる・中身が空・大きすぎる）
    inline bool Unpack(const std::string& msg, uint16_t& port, const char*& data, size_t& size)
    {
        if (msg.size() <= HEADER_SIZE || msg.size() > MAX_MESSAGE) return false;
        port = (uint16_t)(((uint8_t)msg[0] << 8) | (uint8_t)msg[1]);
        data = msg.data() + HEADER_SIZE;
        size = msg.size() - HEADER_SIZE;
        return true;
    }

    /// @brief 副プロトコルの欄（"a, b, c"）に、この形の名前があるか
    inline bool OffersSubprotocol(const std::string& header)
    {
        size_t pos = 0;
        while (pos <= header.size())
        {
            size_t end = header.find(',', pos);
            if (end == std::string::npos) end = header.size();
            size_t b = pos, e = end;
            while (b < e && (header[b] == ' ' || header[b] == '\t')) ++b;
            while (e > b && (header[e - 1] == ' ' || header[e - 1] == '\t')) --e;
            if (header.compare(b, e - b, SUBPROTOCOL) == 0) return true;
            pos = end + 1;
        }
        return false;
    }

    // 1本の中継で、クライアントから受ける量の上限（RelayServer が使う）。平均は毎秒 RATE_* まで、
    // 回線が止まった後にたまって一度に届く分は BURST_* までまとめて通す。
    // 1秒きっかりで数えていたときは、家の回線が止まった後の吐き出し（毎秒約 400 件）を 516 件捨て、ボットが切れた（N2b の比べっこ）
    static constexpr double RATE_MSGS_PER_SEC = 200.0;          ///< 試合は毎秒 60 件ほど
    static constexpr double BURST_MSGS = 1000.0;                ///< 毎秒 60 件なら 16 秒ぶん
    static constexpr double RATE_BYTES_PER_SEC = 64.0 * 1024;   ///< 試合の上りは毎秒 4KB ほど
    static constexpr double BURST_BYTES = 256.0 * 1024;

    /**
     * @brief 上限の数え方（トークンバケット）。時間とともに rate ずつたまり、burst より多くはためない。
     *        通すたびに使った分を減らし、足りなければ通さない。時刻は呼ぶ側が渡す（試験で時間を進められるように）
     */
    struct RateBucket
    {
        double rate;              ///< 1秒にたまる量
        double burst;             ///< ためておける上限（最初は満タン）
        double tokens;            ///< 今たまっている量
        double lastSec = -1.0;    ///< 最後にためた時刻（秒）。負なら、まだ一度もためていない

        RateBucket(double rate_, double burst_) : rate(rate_), burst(burst_), tokens(burst_) {}

        /// @brief nowSec（増えていくだけの秒）までにたまった分を足す
        void Refill(double nowSec)
        {
            if (lastSec >= 0.0 && nowSec > lastSec)
            {
                tokens += (nowSec - lastSec) * rate;
                if (tokens > burst) tokens = burst;
            }
            if (nowSec > lastSec) lastSec = nowSec;
        }
        bool CanSpend(double cost) const { return tokens >= cost; }
        void Spend(double cost) { tokens -= cost; }
    };

    // 中継の開き直し（N3）。TCP は送り直しの待ちを倍々に伸ばすので、数秒の途切れが長い止まりになる。新しい WebSocket は
    // 新しい TCP の接続なので、待ちが伸びていない。詰まったかどうかは橋には分からない（中身を読まないので、返事が来るはずの
    // 送りかが分からない）ので、試合中に ENet の返事が止まったときに、使う側が開き直しを頼む。
    // 開き直すと RelayServer の UDP の口が変わるので、使う側は引っ越しで知らせる
    static constexpr int64_t REOPEN_GAP_MS = 5000;   ///< 開いてからこれだけは開き直さない（RelayServer は同じ IP から4本まで。古い接続が少し残ることがある）

    /// @brief 返事が止まって引っ越しを始めてから、開き直すまで待つ時間（A3）。引っ越しは止まって1秒で始まるので、止まって2秒で開き直す。
    ///        TCP は落ちた分を送り直して自分で戻ることが多い。すぐ開き直すと、送り途中の分を捨てたうえに、つなぎ直す間
    ///        （0.4〜2.7秒）も止まり、3秒で戻らずに試合へつなぎ直すことが続いた（中継で 往復 141ms・ロス 5% から崩れた）
    static constexpr double REOPEN_AFTER_MS = 1000.0;

    /// @brief 頼まれた開き直しをしてよいか。時刻はミリ秒（増えていくだけの時計なら何でもよい）
    /// @param lastOpenMs  最後に WebSocket が開いた時刻（まだ開いていなければ、ずっと前の値）
    inline bool CanReopen(int64_t nowMs, int64_t lastOpenMs)
    {
        return nowMs - lastOpenMs >= REOPEN_GAP_MS;
    }

    /// @brief 今、開き直しを頼むか（A3）。返事が止まって始めた引っ越しが、始めてから REOPEN_AFTER_MS たっても戻らないとき。
    ///        頼まれて始めた引っ越し（開き直した・ネットワークが変わった）では頼まない。1つの止まりで1回だけ
    /// @param migrating     引っ越しの途中（MigrateClient::IsActive）
    /// @param byRequest     その引っ越しを頼まれて始めた（MigrateClient::StartedByRequest）
    /// @param alreadyAsked  この引っ越しで、もう開き直しを頼んだ
    /// @param elapsedMs     引っ越しを始めてからの時間（MigrateClient::ElapsedMs）
    inline bool ShouldReopen(bool migrating, bool byRequest, bool alreadyAsked, double elapsedMs)
    {
        return migrating && !byRequest && !alreadyAsked && elapsedMs >= REOPEN_AFTER_MS;
    }
}
