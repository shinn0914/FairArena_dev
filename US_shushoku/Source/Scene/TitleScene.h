#pragma once
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"
#include "Net/GameMode.h"

/**
 * @class TitleScene
 * @brief タイトル、モードの選択、操作の説明、案内の文。決定のキーのどれかで、選んだモードのマッチングを始める。
 *        最初は1対1 が選ばれているので、展示ではクリック1回で始まる（step3）。
 *        右下の「接続診断」のボタンをクリックすると、マッチングではなく接続診断の画面へ行く（N1）。
 */
class TitleScene : public Scene
{
private:
    bool finished = false;
    UiParts::PressGate gate;   ///< 結果の画面から押したままのキーで、試合を始めないようにする
    float time = 0.0f;         ///< 案内の文の点滅に使う

    GameMode selected = GameMode::Duel;   ///< 選んでいるモード
    bool prevLeft = false;      ///< ← を押した瞬間だけ動かすため
    bool prevRight = false;     ///< → を押した瞬間だけ動かすため
    bool prevConfirm = false;   ///< 決定のキーを押した瞬間だけ始めるため（準備中のカードのクリックを無視したとき用）
    bool toDiag = false;        ///< 右下のボタンで、接続診断へ行く（N1）

    /// @brief 選べるモードの中で、dir（-1 か +1）の向きに1つ動かす。動かせなければそのまま
    void MoveSelection(int dir);

public:
    /// @param initialMode 最初に選んでおくモード（アプリを起動している間は、前に選んだもの）
    TitleScene(Graphics& graphics, GameMode initialMode);

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;

    SceneType GetNextScene() const override;

    bool IsFinished() const override
    {
        return finished;
    }

    /// @brief 選んだモード。SceneManager が覚えておき、マッチングへ渡す
    GameMode GetSelectedMode() const { return selected; }
};