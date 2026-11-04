/**
 * @file DiagScene.h
 * @brief 接続診断の画面（N1）。タイトルの右下のボタンから開くか、サーバーにつながらなかったときに自動で開く。
 *        調べた項目を並べ、最後に「UDP で遊べます／つながりません（原因）」と、NAT について観測から言えることを出す。
 *        外向きの IP は、最後の数字を伏せて出す（画面を撮った動画や配信に、回線の住所が残らないように）。
 */
#pragma once
#include <string>
#include "Scene/Scene.h"
#include "Network/ConnectionDiag.h"
#include "UI/UiParts.h"

class Graphics;

class DiagScene : public Scene
{
public:
    /// @param serverIp  ロビーとゲームサーバーの住所（STUN も同じマシン）
    /// @param automatic つながらなかったので自動で開いた。終わってから少し待って、自分でタイトルへ戻る
    DiagScene(Graphics& graphics, const std::string& serverIp, bool automatic);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return SceneType::Title; }

private:
    ConnectionDiag         diag;
    ConnectionDiag::Report report;   ///< 毎フレーム読む途中経過
    std::string            serverIp;
    bool                   automatic = false;
    bool                   started = false;
    bool                   finished = false;
    float                  time = 0.0f;         ///< 「調べています」の点を動かす
    float                  remain = AUTO_RETURN; ///< 自動で開いたとき、終わってからタイトルへ戻るまでの秒数
    UiParts::PressGate     gate;                ///< 前の画面のクリックで、すぐ閉じないようにする

    /// @brief 自動で開いたとき、結果を出しておく秒数（無人の展示機が止まったままにならないように）
    static constexpr float AUTO_RETURN = 20.0f;
};