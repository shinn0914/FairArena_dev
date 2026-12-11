#pragma once
#include "Net/Packets.h"
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/**
 * @file ReplayFile.h
 * @brief 試合のリプレイの形（R1）。ゲームサーバーが試合中に書き、ランクサーバーが置き、クライアントが再生する。
 *        ヘッダーだけ。どのプロセスも部品を足さずに読み書きできるよう、縮め方も自前にした。
 *
 *        形：先頭8バイト（"FARP"・形の版・通信の版）の後に、記録を並べる。記録は [種類 u8][長さ u16][中身]。
 *          - Info（最初に1回）：試合の番号・ポート・モード・人数・チーム・始まった時刻・マップ・検知のモード
 *          - Packet：全員に配ったパケットそのまま（マップ・名前・ラウンドの始まりと終わり・命中・つながり・試合の終わり）。
 *                    頭に Stamp（試合の始まりからの ms とシムの tick）
 *          - TickKey・TickDelta：毎 tick の全員の見た目（GameState の全員に同じ部分）と、サーバーだけが知る入力
 *                    （ボタン・弾数・画面に出していた tick の申告）。KEY_EVERY ごとに丸ごと（TickKey）、
 *                    間は前の tick との XOR を「0 の続き」で縮めた物（TickDelta）。丸ごとの所から再生を始められる
 *          - Detect：検知1件。Kick：外した。End：終わり（最後の記録）
 */
namespace Replay
{
    static constexpr char MAGIC[4] = { 'F', 'A', 'R', 'P' };
    static constexpr uint16_t FORMAT_VERSION = 1;   ///< 形を変えたら上げる。読む側は知らない版を断る
    static constexpr int KEY_EVERY = 60;            ///< 丸ごとの tick を入れる間隔（tick。1秒）
    /// @brief ディスクの空きがこれを切ったら、ゲームサーバーはリプレイを書かず、ランクサーバーは古いリプレイから消す（RS-3b）
    static constexpr uint64_t MIN_FREE_BYTES = 1536ull * 1024 * 1024;

    /// @brief 置き場所の中の名前「sessionID（16桁の16進）_ポート.farp」。ゲームサーバーが書き、ランクサーバーが同じ名前で探す
    inline std::string FileName(uint64_t sessionId, uint16_t port)
    {
        char name[48];
        std::snprintf(name, sizeof(name), "%016" PRIx64 "_%u.farp", sessionId, (unsigned)port);
        return name;
    }

    /// @brief 記録の種類。知らない種類は読む側が飛ばす（後ろに足せる）
    enum class Rec : uint8_t
    {
        Info = 1,
        Packet = 2,
        TickKey = 3,
        TickDelta = 4,
        Detect = 5,
        Kick = 6,
        End = 7,
    };

#pragma pack(push, 1)
    /// @brief ファイルの頭（8B）
    struct FileHead
    {
        char     magic[4];
        uint16_t version;    ///< FORMAT_VERSION
        uint16_t protocol;   ///< 書いたときの PROTOCOL_VERSION（入っているパケットの形）
    };

    /// @brief 試合の情報（最初に1回）
    struct Info
    {
        uint64_t sessionId;
        uint16_t port;
        uint8_t  mode;                 ///< GameMode
        uint8_t  seats;                ///< 人数
        int64_t  startUnixMs;          ///< 始まった時刻（UNIX ミリ秒）
        uint8_t  team[MAX_PLAYERS];    ///< 席ごとのチーム
        uint8_t  mapPattern;           ///< マップの番号（障害物は Packet の MapData に入る）
        uint8_t  detectMode;           ///< 検知のモード（Detect::Mode）
        uint8_t  pad[2];
    };

    /// @brief 記録の時刻
    struct Stamp
    {
        uint32_t ms;     ///< 試合の始まりからの ms（ラウンドの合間と止めている間も進む）
        uint32_t tick;   ///< そのときのシムの tick
    };

    /// @brief 毎 tick の頭
    struct TickHead
    {
        Stamp    at;
        uint16_t roundRemainTicks;   ///< ラウンドの残り（tick）
        uint8_t  seats;              ///< 後ろの SeatTick の数
        uint8_t  flags;              ///< 今は 0
    };

    /// @brief 毎 tick の1人分
    struct SeatTick
    {
        PlayerView view;     ///< 全員に配った見た目（位置・向き・HP・撃ったか）
        uint8_t  buttons;    ///< 使った入力のボタン（BTN_*）
        uint8_t  ammo;       ///< 弾倉の残り
        uint8_t  flags;      ///< SEAT_*
        uint16_t viewBack;   ///< 画面に出していた tick が、この tick からどれだけ前か（1/256 tick）。NO_VIEW は申告なし
    };

    /// @brief 検知1件
    struct DetectRec
    {
        Stamp    at;
        uint8_t  seat;
        uint8_t  kind;    ///< Detect::Kind
        uint8_t  stage;   ///< 1 ありえない・2 疑わしい・3 統計
        uint8_t  flags;   ///< DETECT_LINE・DETECT_KICKED（AdminMessages.h と同じ値）
        uint32_t count;   ///< その種類の、この試合での回数
    };

    /// @brief 検知で外した
    struct KickRec
    {
        Stamp   at;
        uint8_t seat;
        uint8_t reason;   ///< KICK_INVALID_INPUT・KICK_REPEATED
    };

    /// @brief 終わり（最後の記録）
    struct EndRec
    {
        Stamp   at;
        uint8_t winnerTeam;   ///< 管理の要約と同じ（WINNER_NONE・MATCH_VOID などを含む）
        uint8_t endReason;    ///< END_*
        uint8_t pad[2];
    };
#pragma pack(pop)

    static constexpr uint8_t SEAT_GONE = 1;        ///< 切れている・抜けた・外れた
    static constexpr uint8_t SEAT_RELOADING = 2;   ///< リロード中
    static constexpr uint16_t NO_VIEW = 0xFFFF;
    static constexpr size_t RECORD_HEAD = 3;       ///< 記録の頭（種類と長さ）
    static constexpr size_t MAX_BODY = 0xFFFF;     ///< 1つの記録の中身の上限
    static constexpr uint8_t DETECT_MODE_HIDDEN = 0xFF;   ///< プレイヤーに配る版の Info::detectMode（伏せてある。R3c）

    static_assert(sizeof(FileHead) == 8, "replay file head changed");
    static_assert(sizeof(SeatTick) == 23, "replay seat tick changed");

    /// @brief n 人分の毎 tick の大きさ（縮める前）
    constexpr size_t TickSize(int seats) { return sizeof(TickHead) + sizeof(SeatTick) * (size_t)seats; }

    /**
     * @brief 前の tick との XOR を縮める。トークン c が 0x80 より小さければ、続く c+1 バイトがそのままの XOR。
     *        0x80 以上なら、(c - 0x7F) 個の 0（前の tick と同じ）。どちらも1トークンで128バイトまで
     */
    inline void Pack(const uint8_t* cur, const uint8_t* prev, size_t n, std::vector<uint8_t>& out)
    {
        out.clear();
        size_t i = 0;
        while (i < n)
        {
            if ((cur[i] ^ prev[i]) == 0)
            {
                size_t z = 0;
                while (i + z < n && z < 128 && (cur[i + z] ^ prev[i + z]) == 0) ++z;
                out.push_back((uint8_t)(0x7F + z));
                i += z;
                continue;
            }
            // そのままの続き。0 が2つ続く所（または最後の 0）で切って、0 の続きのトークンに譲る
            const size_t start = i;
            while (i < n && i - start < 128)
            {
                if ((cur[i] ^ prev[i]) == 0 && (i + 1 == n || (cur[i + 1] ^ prev[i + 1]) == 0)) break;
                ++i;
            }
            out.push_back((uint8_t)(i - start - 1));
            for (size_t k = start; k < i; ++k) out.push_back((uint8_t)(cur[k] ^ prev[k]));
        }
    }

    /// @brief Pack を戻す。形が合わなければ false
    inline bool Unpack(const uint8_t* in, size_t inSize, const uint8_t* prev, size_t n, uint8_t* cur)
    {
        size_t p = 0, o = 0;
        while (p < inSize)
        {
            const uint8_t c = in[p++];
            if (c < 0x80)
            {
                const size_t len = (size_t)c + 1;
                if (len > inSize - p || len > n - o) return false;
                for (size_t k = 0; k < len; ++k) cur[o + k] = (uint8_t)(prev[o + k] ^ in[p + k]);
                p += len;
                o += len;
            }
            else
            {
                const size_t z = (size_t)c - 0x7F;
                if (z > n - o) return false;
                std::memcpy(cur + o, prev + o, z);
                o += z;
            }
        }
        return o == n;
    }

    /**
     * @brief リプレイを頭から読む。visit(Rec 種類, const uint8_t* 中身, size_t 長さ) を記録ごとに呼ぶ。
     *        TickDelta は丸ごとに戻してから TickKey として渡す。形が壊れていたら、そこで false
     */
    template <class Visit>
    inline bool Read(const uint8_t* data, size_t size, Visit&& visit)
    {
        FileHead head{};
        if (size < sizeof(head)) return false;
        std::memcpy(&head, data, sizeof(head));
        if (std::memcmp(head.magic, MAGIC, sizeof(MAGIC)) != 0 || head.version != FORMAT_VERSION) return false;
        std::vector<uint8_t> tick, next;
        size_t p = sizeof(head);
        while (p < size)
        {
            if (size - p < RECORD_HEAD) return false;
            const Rec kind = (Rec)data[p];
            const size_t len = (size_t)data[p + 1] | ((size_t)data[p + 2] << 8);
            p += RECORD_HEAD;
            if (len > size - p) return false;
            const uint8_t* body = data + p;
            if (kind == Rec::TickKey)
            {
                tick.assign(body, body + len);
                visit(Rec::TickKey, tick.data(), tick.size());
            }
            else if (kind == Rec::TickDelta)
            {
                if (tick.empty()) return false;
                next.resize(tick.size());
                if (!Unpack(body, len, tick.data(), tick.size(), next.data())) return false;
                tick.swap(next);
                visit(Rec::TickKey, tick.data(), tick.size());
            }
            else
            {
                visit(kind, body, len);
            }
            p += len;
        }
        return true;
    }

    /**
     * @brief プレイヤーに配る版を作る（R3c）。検知の記録（Detect）を抜き、Info の検知のモードを伏せる。
     *        検知は管理者だけが見る（ずるをする人に、どこで見つかったかを教えない）。外した（Kick）は試合の中でも知らせているので残す。
     *        TickDelta は1つ前の tick の記録との差なので、間のほかの記録を抜いても読める。形が壊れていたら false
     */
    inline bool ForPlayers(const std::string& in, std::string& out)
    {
        out.clear();
        FileHead head{};
        if (in.size() < sizeof(head)) return false;
        std::memcpy(&head, in.data(), sizeof(head));
        if (std::memcmp(head.magic, MAGIC, sizeof(MAGIC)) != 0 || head.version != FORMAT_VERSION) return false;
        out.reserve(in.size());
        out.append(in, 0, sizeof(head));
        size_t p = sizeof(head);
        while (p < in.size())
        {
            if (in.size() - p < RECORD_HEAD) return false;
            const Rec kind = (Rec)(uint8_t)in[p];
            const size_t len = (size_t)(uint8_t)in[p + 1] | ((size_t)(uint8_t)in[p + 2] << 8);
            if (len > in.size() - p - RECORD_HEAD) return false;
            if (kind != Rec::Detect)
            {
                const size_t at = out.size() + RECORD_HEAD;
                out.append(in, p, RECORD_HEAD + len);
                if (kind == Rec::Info && len >= sizeof(Info)) out[at + offsetof(Info, detectMode)] = (char)DETECT_MODE_HIDDEN;
            }
            p += RECORD_HEAD + len;
        }
        return true;
    }
}
