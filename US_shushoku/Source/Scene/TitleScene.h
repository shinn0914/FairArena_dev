#pragma once
#include <string>
#include <memory>
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Render/Graphics.h"
#include "UI/UiParts.h"
#include "UI/OptionsOverlay.h"
#include "Net/GameMode.h"
#include "Scene/TitleIntro.h"
#include "Scene/TitleLogo.h"

class AudioManager;
class TitleStage;

/**
 * @class TitleScene
 * @brief タイトル、モードの選択、案内の文。決定のキーのどれかで、選んだモードのマッチングを始める。
 *        最初は1対1 が選ばれているので、展示ではクリック1回で始まる（step3）。
 *        右下の「接続診断」のボタンをクリックすると、マッチングではなく接続診断の画面へ行く（N1）。
 *        ESC で試合中と同じ設定画面を開く（通信の経路を、つなぐ前に変えられるように。N2b）。操作の説明もそこの「操作方法」にある。
 *        後ろでは記録した試合（TitleStage）が流れる。画面の真ん中は空けて、ロゴは上、モードのカードと案内は下に置く。
 *        15秒さわらないとメニューを薄くして試合を見せ、マウスかキーで戻す（戻すときの操作では試合を始めない）。
 *        起動して初めのタイトルだけ、メニューの前にイントロ（TitleIntro）を流す。クリックか ESC で飛ばせる。
 */
class TitleScene : public Scene
{
private:
    AudioManager& audio;       ///< 設定画面の音量をすぐ反映するため
    TitleStage& stage;         ///< 背景で流す試合（SceneManager が持つ）
    OptionsOverlay options{ false };   ///< ESC で開く設定画面。閉じてもカーソルは掴まない（タイトルはマウスで選ぶ）
    bool finished = false;
    UiParts::PressGate gate;   ///< 結果の画面から押したままのキーで、試合を始めないようにする
    float time = 0.0f;         ///< 案内の文の点滅に使う

    GameMode selected = GameMode::Duel;   ///< 選んでいるモード
    bool prevLeft = false;      ///< ← を押した瞬間だけ動かすため
    bool prevRight = false;     ///< → を押した瞬間だけ動かすため
    bool prevConfirm = false;   ///< 決定のキーを押した瞬間だけ始めるため（準備中のカードのクリックを無視したとき用）
    bool toDiag = false;        ///< 右下のボタンで、接続診断へ行く（N1）
    bool toAccount = false;     ///< 右上のボタンで、アカウントの画面へ行く（B2b）
    bool toRecords = false;     ///< 右上の「戦績」で、戦績の画面へ行く（R3a）
    bool toRange = false;       ///< 左下の「射撃場」で、射撃場へ行く
    std::string notice;         ///< 右上に出す知らせ（ログインが切れた・ログアウトした など。B2b）
    float noticeLeft = 0.0f;    ///< 知らせを出しておく残りの秒数
    float idleTime = 0.0f;      ///< さわらずにいる秒数。15秒でメニューを薄くする
    float menuAlpha = 1.0f;     ///< メニューの濃さ（1＝ふつう、0＝薄い）。なめらかに変える
    float prevMouseX = 0.0f;    ///< 前のフレームのカーソル（HUD の座標）。動いたら、さわったことにする
    float prevMouseY = 0.0f;
    std::unique_ptr<TitleIntro> intro;   ///< 起動したときだけのイントロ。終わるか飛ばしたら消す
    bool prevSkip = true;       ///< 飛ばすキーの立ち上がり用。起動したときに押していたキーでは飛ばさない
    float skipFlash = 0.0f;     ///< 飛ばしたときに重ねる黒（1→0）。黒から明けて会場へ切り替える
    TitleLogo logo;             ///< ロゴ（ときどき波のように弾む字と、横切る光の帯）。イントロの後から動かす
    // モードのカードの動き：選んだカードがバネで弾んで少し大きくなり、光の帯が横切る（カードは3枚）
    float cardPop[3] = {};      ///< カードごとの弾み（0＝ふつう、1＝選んだ大きさ）。バネで動かす
    float cardPopSpeed[3] = {}; ///< その速さ
    float cardStepLeft = 0.0f;  ///< バネをまだ進めていない時間
    float cardShine = 0.0f;     ///< 選んだカードに光の帯を通し始めてからの秒数
    int poppedCard = -1;        ///< 弾ませたカード。選んでいるカードと違ったら、新しいカードを弾ませる（-1＝まだ。メニューが出たときに弾む）

    /// @brief 選べるモードの中で、dir（-1 か +1）の向きに1つ動かす。動かせなければそのまま
    void MoveSelection(int dir);
    /// @brief モードのカードの弾み（バネ）と光の帯の時刻を進める。選ぶモードが変わったら、新しいカードをはじく
    void UpdateCards(float dt);

public:
    /// @param initialMode 最初に選んでおくモード（アプリを起動している間は、前に選んだもの）
    /// @param audio       設定画面の音量を反映する先
    /// @param stage       背景で流す試合
    /// @param withIntro   メニューの前にイントロを流すか（起動して初めのタイトルだけ）
    TitleScene(Graphics& graphics, GameMode initialMode, AudioManager& audio, TitleStage& stage, bool withIntro);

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