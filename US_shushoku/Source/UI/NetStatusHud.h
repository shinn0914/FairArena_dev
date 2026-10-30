/**
 * @file NetStatusHud.h
 * @brief 回線の状態の表示（H）。普段は目安を超えたものだけ左上に小さく出し、
 *        設定の「回線の数字を常に出す」で全部の数字を出しっぱなしにもできる。
 *        右上はキルの表示が使っているので、左上に置く。
 */
#pragma once
#include "Network/NetworkManager.h"

class Graphics;

class NetStatusHud
{
public:
    /// @brief 毎フレーム呼ぶ。目安を超えている時間・下回っている時間を数え、出す・消すを決める
    void Update(float dt, const NetworkManager::NetStats& stats);

    /// @brief BeginHUD と EndHUD の間で呼ぶ
    /// @param alwaysShow true なら全部の数字を出す（目安を超えたものは警告の色）
    void Draw(Graphics& g, bool alwaysShow) const;

private:
    enum Item { PING, JITTER, DOWN_LOSS, UP_LOSS, ITEM_COUNT };

    NetworkManager::NetStats stats{};
    float overSec[ITEM_COUNT] = {};    ///< 目安を続けて超えている時間(s)
    float underSec[ITEM_COUNT] = {};   ///< 目安を続けて下回っている時間(s)
    bool  warn[ITEM_COUNT] = {};       ///< 警告を出しているか

    static constexpr float  SHOW_AFTER_SEC = 2.0f;   ///< これだけ続けて超えたら出す
    static constexpr float  HIDE_AFTER_SEC = 3.0f;   ///< これだけ続けて下回ったら消す（点滅させない）
    static constexpr double PING_WARN_MS = 100.0;
    static constexpr double JITTER_WARN_MS = 20.0;
    static constexpr double LOSS_WARN_PCT = 2.0;     ///< 下りと上りで同じ目安
};