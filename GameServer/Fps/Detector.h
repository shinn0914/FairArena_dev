#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include "Link/AdminMessages.h"
#include "Net/Packets.h"
#include "Sim/MoveSim.h"

/**
 * @file Detector.h
 * @brief チートの検知（管理と検知の段 M4）。ゲームサーバーが、暗号をほどけた入力と、判定の途中で
 *        分かったことから、ありえない操作と疑わしい操作を数える。
 *        外すと決める材料は、その席の鍵を持つ人しか作れない入力の中身だけ（改ざんしたパケットは送り元を偽れるので数えない）。
 *        判定は試験できるよう、GameSession から切り離した関数と小さな入れ物にしてある。
 */
namespace Detect
{
    /// @brief 検知の種類。数字は管理ページとの取り決めにも使うので、後ろに足すだけにする
    enum class Kind : uint8_t
    {
        Pitch = 0,      ///< 段1：上下の向きが ±90° を超える
        Buttons = 1,    ///< 段1：使っていないボタンのビットが立っている
        Buffer = 2,     ///< 段1：申告した補間のバッファが上限（7 tick）を超える（版6のクライアントは上限で切る）
        ViewAhead = 3,  ///< 段1：入力が届くより新しい tick を見ていたと申告した（M4d の計測で、正直な人は荒れた回線でも0回）
        Speed = 4,      ///< 段2：入力の tick が、サーバーの時計より速く進む（時間の改造）
        OldView = 5,    ///< 段2：古い側へ引き戻した申告が続く（隠れる前の相手を撃とうとしている）
        Stuffing = 6,   ///< 数えるだけ：入力が溜まりすぎてキューを組み直した（回線の詰まりでも起きる）
        Count
    };
    constexpr int KIND_COUNT = (int)Kind::Count;
    static_assert(KIND_COUNT <= ADMIN_DETECT_KINDS, "検知の種類が、管理ページの取り決め（ADMIN_DETECT_KINDS）に入りきらない");

    /// @brief 確かさの段。段1は1回で、段2は続いたら外す。数えるだけのものは外さない
    enum class Stage : uint8_t { Impossible = 1, Suspicious = 2, CountOnly = 3 };

    /// @brief GameServer の --detect。記録だけ（record）で誤検知を測ってから、外す（enforce、M4e）
    enum class Mode : uint8_t { Off = 0, Record = 1, Enforce = 2 };
    static_assert((uint8_t)Mode::Off == DETECT_OFF && (uint8_t)Mode::Record == DETECT_RECORD && (uint8_t)Mode::Enforce == DETECT_ENFORCE,
        "Mode の番号は、管理ページの取り決め（DETECT_*）と同じにする");

    /// @brief 種類ごとの名前（ログと管理ページ）と段
    struct KindInfo
    {
        const char* name;
        Stage       stage;
    };
    const KindInfo& Info(Kind k);

    // ===== 段1：1つの入力パケットで分かるもの =====

    /// 上下の向きの上限。Angle16 は 65536 で1周なので 16384 が 90°。クライアントは ±89.4°（約 ±16275）で止める
    constexpr int32_t PITCH_LIMIT = 16384;
    /// 使っているボタンのビット（Sim/MoveSim.h の BTN_*）。ほかのビットはクライアントが立てない
    constexpr uint8_t BUTTONS_USED = BTN_FWD | BTN_BACK | BTN_LEFT | BTN_RIGHT | BTN_JUMP | BTN_SHOOT | BTN_RELOAD;

    /// @brief 上下の向きが範囲外か。Angle16 の pitch は符号つきの値を uint16 に入れて送られる
    bool PitchOutOfRange(uint16_t pitch);
    /// @brief 使っていないボタンのビットが立っているか
    bool UnusedButtons(uint8_t buttons);
    /// @brief 入力パケット1つを確かめる。重ねて送る3つ分（今と1つ前と2つ前）のどれか1つでも当たれば数える
    ///        （数はパケットの数。同じ入力を3回重ねて送るので、1つの入力が最大3回数えられる）
    /// @param maxBufferTicks 申告してよい補間のバッファの上限（tick）
    /// @return 見つけた種類のビット（1 << Kind）
    uint32_t CheckInput(const PlayerInputPacket& p, uint32_t maxBufferTicks);
    inline bool Has(uint32_t mask, Kind k) { return (mask & (1u << (uint32_t)k)) != 0; }

    // ===== 段2：時間の改造 =====

    constexpr double SPEED_WINDOW_MS = 10000.0;   ///< 比べる窓（10秒）
    constexpr double SPEED_RATIO_LIMIT = 1.05;    ///< これより速く進んだ窓を数える（M4d で測って決める）
    constexpr uint32_t SPEED_STRIKE_LIMIT = 2;    ///< 続けて超えた窓がこの数になったら外す線

    /**
     * @class SpeedWindow
     * @brief 入力の tick がサーバーの時計（壁時計）より速く進んでいないかを、窓ごとに比べる。
     *        届いた入力ごとに「入力の tick − 今の時刻（tick）」を取り、窓の中の最大を前の窓の最大と比べる。
     *        回線の遅れや止まりは入力を遅らせるだけなので最大は伸びず、止まった後にまとめて届いても
     *        本当の速さを超えない。クライアントが自分のシムを速く回したときだけ、最大が伸び続ける。
     *        サーバーのシムの tick ではなく壁時計で比べるので、サーバーが止まった分も入らない。
     *        ラウンドの合間と試合を止めている間は、Hold で時計を止める（人のクライアントはその間 tick を進めない）。
     */
    class SpeedWindow
    {
    public:
        void Reset() { *this = SpeedWindow{}; }

        /**
         * @brief ラウンドの合間と試合を止めている間は時計を止める（on = true）。人のクライアントはその間 tick を進めず、
         *        ボットは進めるので、明けた（on = false）次の入力で、止める前の最後の入力と続くように番号の段差を消す
         */
        void Hold(bool on, double nowMs);

        /**
         * @brief 入力が届いた
         * @param tick  その入力の番号（パケットのいちばん新しい tick）
         * @param nowMs サーバーの時計（ミリ秒）
         * @param ratio 窓が閉じて前の窓と比べられたら、入力の tick がサーバーの時計の何倍の速さで進んだかを書く
         * @return 比べたら true
         */
        bool Feed(uint32_t tick, double nowMs, double& ratio);

    private:
        bool   haveCur = false, havePrev = false;
        double curStartMs = 0.0, curMax = 0.0;
        double prevStartMs = 0.0, prevMax = 0.0;
        bool   held = false, rebase = false, haveLast = false;
        double heldAtMs = 0.0, heldMs = 0.0;   ///< 止めた時刻と、止めていた長さの合計
        double shift = 0.0;                    ///< 段差を消すために足す tick
        double lastOffset = 0.0;               ///< 最後の入力の「tick − 時計」（段差を消した後）
    };

    // ===== 段2：窓の中の回数 =====

    constexpr uint32_t OLDVIEW_WINDOW_TICKS = 1800;   ///< 古い申告を数える窓（30秒）
    constexpr uint32_t OLDVIEW_LIMIT = 3;             ///< 窓の中でこの回数になったら外す線（M4d で決める）
    /// まとめて1回と数える長さ（1秒）。クライアントのフレームが詰まると、追いつく間（最大 250ms）は
    /// 同じ表示の tick のまま何発も撃つので、正直な人でも古い申告が続けて出る（EC2 で自分が試合をしたとき3回続いた）
    constexpr uint32_t OLDVIEW_MERGE_TICKS = 60;

    /// 古い申告として数えるのは、信用する範囲（LimitDeclaredRewind の古い端）をこれより大きく超えたときだけ（20 tick＝約333ms）。
    /// 正直な人も、回線の揺れ（clumsy で最大 6.4 tick）とフレームの詰まりの追いつき（最大 15.5 tick）で少し超える（M4d の計測）。
    /// 少し超えるだけの申告は判定の側で範囲まで引き戻すので、改造していても得にならない
    constexpr double OLDVIEW_MARGIN_TICKS = 20.0;
    /// 届く前の tick の申告として数えるのは、新しい側の端（入力がキューで待った分）をこれより大きく下回ったときだけ（端数の丸めの分）
    constexpr double VIEWAHEAD_MARGIN_TICKS = 2.0;

    /// @brief 古い側へ引き戻した申告を、古い申告として数えるか
    /// @param declaredBack 申告した巻き戻し（tick）
    /// @param limit        引き戻した先（信用する範囲の古い端）
    /// @param viewLag      クライアントの画面が止まっていた分（ViewLag、tick）。その分は古くても数えない
    inline bool CountsAsOldView(double declaredBack, double limit, double viewLag = 0.0)
    {
        return declaredBack - viewLag - limit > OLDVIEW_MARGIN_TICKS;
    }
    /// @brief 新しい側へ引き戻した申告を、届く前の tick の申告として数えるか（limit は新しい側の端）
    inline bool CountsAsViewAhead(double declaredBack, double limit) { return limit - declaredBack > VIEWAHEAD_MARGIN_TICKS; }

    /**
     * @class ViewLag
     * @brief クライアントの画面が止まっていた長さ（tick）を、入力の流れから測る。
     *        下りが止まると、クライアントは最後に届いた tick の姿のまま待ち、その tick を申告し続ける（外挿しない）。
     *        画面も本当にその姿なので、申告はうそではないが、止まっている間に古くなっていく（11/16 に正直な人が外された）。
     *        入力の tick は止まりと関係なく 1 ずつ進むので、申告の tick がそれより進まなかった分を積めば、止まっていた長さになる。
     *        止まりが明けてまとめて届くと申告は今に追いつくので、0 に戻る。
     *        改造で申告をずっと古くしても（いつも 40 tick 古い、など）、申告は入力と同じ速さで進むので積もらない。
     *        申告が前より戻った分も積まない（正直なクライアントの申告は、補間のバッファの分しか戻らない）。
     *        わざと申告を止め続ける改造は数えられないが、判定は信用する範囲まで引き戻すので得にはならない。
     *        ラウンドの合間はシムが止まって申告も止まるが、入力の tick は進む。入力の番号を組み直すとき
     *        （ラウンドの開始・復帰・組み直し）に Reset で測り直す（しないと合間ごとに約 180 tick 積もる。12/06 に EC2 で見つけた）。
     */
    class ViewLag
    {
    public:
        /// @brief 本物の入力を使うたびに呼ぶ（推測で埋めた tick では呼ばない）
        /// @param inputTick その入力の tick
        /// @param viewTick  その入力の申告（1/256 tick 単位、0 は申告なし）
        void Feed(uint32_t inputTick, uint32_t viewTick);
        /// @brief 入力の番号を組み直したときに呼ぶ。次の入力から測り直す
        void Reset() { have = false; lag = 0.0; }
        /// @brief 今の遅れ（tick）
        double Lag() const { return lag; }

    private:
        bool     have = false;
        uint32_t lastInput = 0;
        uint32_t lastView = 0;
        double   lag = 0.0;
    };

    /**
     * @class WindowCount
     * @brief 直近の windowTicks の間に何回あったかを数える。mergeTicks を渡すと、前に数えた1回から
     *        mergeTicks の間に起きた分は数えない（ずっと続けば mergeTicks ごとに1回ずつ数える）
     */
    class WindowCount
    {
    public:
        explicit WindowCount(uint32_t windowTicks, uint32_t mergeTicks = 0) : window(windowTicks), merge(mergeTicks) {}
        /// @brief 1回あった。窓の中の回数（今の分を含む）を返す
        uint32_t Hit(uint32_t nowTick);
        /// @brief 窓の中の回数
        uint32_t InWindow(uint32_t nowTick);
        void Reset() { hits.clear(); }

    private:
        void Drop(uint32_t nowTick);
        uint32_t window;
        uint32_t merge;
        std::deque<uint32_t> hits;
    };

    // ===== 1席分 =====

    constexpr uint32_t LOG_FIRST = 3;   ///< 種類ごとに、最初のこの回数だけ1行ずつログに出す（あとは試合の終わりにまとめて）

    /**
     * @struct Seat
     * @brief 1席分の検知の記録（試合ごと）
     */
    struct Seat
    {
        uint32_t    counts[KIND_COUNT] = {};
        SpeedWindow speed;
        uint32_t    speedStrikes = 0;      ///< 続けて超えた窓の数
        double      speedMaxRatio = 0.0;   ///< いちばん速かった窓（0 はまだ比べていない）
        double      speedLastRatio = 0.0;  ///< いちばん新しい窓（管理ページの今の試合、M4b）
        WindowCount oldView{ OLDVIEW_WINDOW_TICKS, OLDVIEW_MERGE_TICKS };
        uint32_t    oldViewInWindow = 0;   ///< 今の窓の中の古い申告の回数
        uint32_t    oldViewMax = 0;        ///< 窓の中の回数の最大
        ViewLag     viewLag;               ///< 画面が止まっていた長さ（古い申告から差し引く）
        bool        overLine = false;      ///< 外す線を越えた（記録だけのモードでは数えるだけ）
        Kind        overLineKind = Kind::Count;
    };

    /// @brief この種類で、今の記録が外す線を越えているか（M4e で enforce のときに外す）。
    ///        数えるだけのもの（入力の詰め込み）は越えない
    bool CrossesLine(Kind k, const Seat& s);

    /// @brief --detect= の値を読む（off・record・enforce）
    bool ParseMode(const std::string& s, Mode& out);
    const char* ModeName(Mode m);

    /// @brief 1席分の記録を、管理ページへ送る形にする（試合の様子と要約の後ろ、7791 の版3。M4b）
    /// @param oldViewInWindow 今の窓の中の古い申告の回数（試合の様子では今の値、要約では 0）
    void FillAdmin(const Seat& s, uint32_t oldViewInWindow, AdminSeatDetect& out);
    /// @brief モードと外す線を、管理ページへ送る形にする
    void FillRules(Mode m, AdminDetectRules& out);
}
