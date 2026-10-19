#pragma once
#include <vector>
#include "../ServerPlayer.h"   // AABB（マップの障害物）と ServerPlayer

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
};

/// @brief 1 tick 分の当たりをまとめて HP に反映する。HP が 0 になった人は、全部の弾を
///        受けてからまとめて倒す。この tick に倒れた人数を返す。
int ApplyHits(LandedHit* hits, int hitCount, ServerPlayer* players, int playerCount);