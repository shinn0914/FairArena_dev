#pragma once
#include <cstdint>
#include <vector>
#include "../ServerPlayer.h"   // AABB（マップの障害物）と ServerPlayer
#include "Net/TickClock.h"     // クライアントの補間のバッファの上限

/**
 * @file ShotJudge.h
 * @brief 1発の弾が誰に当たるかと、1 tick 分の当たりをまとめて HP に反映する処理（step2b）。
 *
 *        ENet も試合も知らない。ラグ補償（相手をいつの位置へ戻すか）は試合（GameSession）が
 *        決め、ここには戻した後の位置を渡す。そのため、自己試験（GameServerTests）から
 *        決まった配置を渡して確かめられる。
 *
 *        1 tick の中では、次の順で使う。
 *          1. 全員の弾について JudgeShot で当たる相手を探す（生死は tick の始めのまま）
 *          2. ApplyHits でまとめて HP を減らし、0 になった人をまとめて倒す
 *        こうすると、同じ tick に撃ち合った2人は両方倒れる（相討ち）。
 *        席の順に1人ずつ判定していた頃は、先に処理される席が必ず勝っていた。
 */

/// @brief 弾の通り道。目の位置と、長さ1の向き
struct ShotRay { float ox, oy, oz, dx, dy, dz; };

/// @brief 弾が当たりうる1人分。足元の位置は、ラグ補償で戻した後のもの
struct ShotTarget
{
    bool  canBeHit = false;      ///< 撃った本人・味方・倒れている人は false（弾がすり抜ける）
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

/// @brief 1発の判定の結果
struct ShotHit
{
    int   target = -1;     ///< 当たった席。当たらなければ -1
    bool  head = false;    ///< 頭に当たった
    float dist = 0.0f;     ///< 目から、当たった所までの距離
};

/// @brief 弾が当たる相手を探す。当たりうる人のうち、通り道でいちばん手前の1人だけに当たる。
///        間に障害物があれば止まる（遮蔽は、相手の胴の高さまでの線で調べる。クライアントの
///        命中予測と同じ）。
ShotHit JudgeShot(const ShotRay& ray, const ShotTarget* targets, int count,
    const std::vector<AABB>& walls);

/// @brief 当たった1発分
struct LandedHit
{
    int target = 0;        ///< 当たった席
    int damage = 0;
    int remainingHp = 0;   ///< ApplyHits が書き込む：この1発を受けた後の HP
    int dealt = 0;         ///< ApplyHits が書き込む：実際に減らした HP（倒した後の余りは入れない。B2d-1）
    bool killed = false;   ///< ApplyHits が書き込む：この1発で HP が 0 になった（同じ tick の2発目以降は false）
};

/// @brief 1 tick 分の当たりをまとめて HP に反映する。HP が 0 になった人は、全部の弾を
///        受けてからまとめて倒す。この tick に倒れた人数を返す。
int ApplyHits(LandedHit* hits, int hitCount, ServerPlayer* players, int playerCount);

/// @brief クライアントの補間のバッファの上限（TickClock::MAX_BUFFER_MS = 100ms）を tick にしたもの。
///        クライアントも同じ値で切って送る（版6。定義は TickClock::MAX_BUFFER_TICKS の1か所）
constexpr uint32_t MAX_VIEW_BUFFER_TICKS = TickClock::MAX_BUFFER_TICKS;
static_assert(MAX_VIEW_BUFFER_TICKS* TickClock::TICK_MS >= TickClock::MAX_BUFFER_MS,
    "補間のバッファの上限を、サーバーの巻き戻しの上限が覆っていない");

/// @brief 申告を信用する古い側に、バッファの上限とは別に残す余裕（tick）。
///        正直なクライアントでも、フレームが止まった直後の数 tick は、同じ「画面に出していた tick」の
///        入力がまとめて届くので、その分だけ古く見える。手元の計測（揺れ 0・下り 30/60ms・上り 30ms）では、
///        申告は回線とキュー待ちより最大 8.7 tick 古かった（バッファ＋まとめて届いた分）
constexpr uint32_t VIEW_SLACK_TICKS = 3;

/// @brief 申告をどちら側へ引き戻したか。TooNew＝届くより新しい tick を見ていたと申告、TooOld＝信用する範囲より古い（M4 の検知）
enum class RewindClamp : uint8_t { None, TooNew, TooOld };

/// @brief ラグ補償で、撃った人が申告した「画面に出していた tick」までの巻き戻しを、信用する範囲に収める（E part 2）。
///        申告は書き換えられるので、不正に使えるのは古い側（隠れる前の相手を撃てる）。
///        古い側の上限は、サーバーが測った回線（往復＋ATD）とキュー待ちに、補間のバッファの上限と
///        VIEW_SLACK_TICKS を足した所。新しい側の下限は、この入力がサーバーに届いた tick
///        （＝今から queueWait 前）で、それより新しい相手は画面に出ていたはずがない。
/// @param declaredBack 申告どおりの巻き戻し（今の tick − 画面に出していた tick）
/// @param measuredBack サーバーが測った回線の往復と ATD（tick）
/// @param queueWait    この入力がキューで待った tick
/// @param clamped      範囲へ引き戻したら true を書く
/// @param side         どちら側へ引き戻したか（検知に使う。M4）。要らなければ nullptr
/// @return 使う巻き戻し（tick）
double LimitDeclaredRewind(double declaredBack, double measuredBack, uint32_t queueWait, bool& clamped,
    RewindClamp* side = nullptr);