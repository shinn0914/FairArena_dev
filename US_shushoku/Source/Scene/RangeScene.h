/**
 * @file RangeScene.h
 * @brief 射撃場。サーバーにつながずに、1人で撃つ練習をする画面。
 */
#pragma once
#include <cstdint>
#include <string>
#include "Scene/Scene.h"
#include "Scene/SceneType.h"
#include "Scene/ShotFeel.h"
#include "World/World.h"
#include "World/Camera.h"
#include "Render/Model.h"
#include "Sim/MoveSim.h"
#include "Sim/WeaponSim.h"
#include "UI/OptionsOverlay.h"

class Graphics;
class AudioManager;

/**
 * @class RangeScene
 * @brief 射撃場。動きと武器は、試合と同じ決定論シム（SimStep・WeaponStep）をこの画面だけで回す。
 *        当たりの判定も、試合のサーバーと同じ箱（Hitbox）と同じ手順で、その場で決める。
 *        通信はしないので、サーバーが無くても遊べる。的は相手の模型を3体（近い・動く・遠い）。
 *        倒した的は少し待つと戻る。予備の弾は減らない。左上に命中の記録を出す。
 *        F5 で記録を消す。Esc の設定画面の「タイトルへ戻る」でタイトルへ戻る
 */
class RangeScene : public Scene
{
public:
    static constexpr int TARGET_COUNT = MAX_PLAYERS - 1;   ///< 的の数。自分の席を除いた、相手の模型の数

    RangeScene(Graphics& graphics, AudioManager& audio);
    ~RangeScene();

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return SceneType::Title; }

    /// @brief マッチングを待つ間に使うとき（MatchmakingScene が持って、毎フレーム呼ぶ）。
    ///        上の真ん中にこの文（「探しています」）を出し、設定画面のボタンを「マッチングをやめる」にする
    /// @param text  出す文
    /// @param dots  文の後ろに付ける点の数（0〜3。探している途中だと分かるように増やす）
    void SetBanner(const std::string& text, int dots);

private:
    /// @brief 的の1体
    struct Target
    {
        float homeX = 0.0f;     ///< 足元の x（動く的は、動きの真ん中）
        float z = 0.0f;         ///< 足元の z
        float swing = 0.0f;     ///< 左右に動く幅（片側）。0 なら動かない
        float speed = 0.0f;     ///< 動く速さ（units/s）
        float x = 0.0f;         ///< 今の x
        float dir = 1.0f;       ///< 今の動く向き（+1 か -1）
        int   hp = 100;
        float respawn = 0.0f;   ///< 倒れてから戻るまでの残り(s)
    };

    /// @brief 的を動かし、倒れた的を戻し、模型を今の位置に置く
    void UpdateTargets(float dt);
    /// @brief シムを1 tick 進める（入力を読む → 動き → 武器 → 撃ったら判定）
    void StepTick();
    /// @brief 撃った弾がどの的に当たったかを、サーバーと同じ手順で決めて、ダメージを入れる
    void JudgeShot(const FireEvent& fire);
    /// @brief 記録を消す（F5）
    void ResetStats();
    /// @brief 手前の銃の銃口（GameScene::MuzzleWorldPos と同じ式）
    DirectX::SimpleMath::Vector3 MuzzleWorldPos();

    AudioManager& audio;
    World world;
    Camera camera;
    Model viewModel;          ///< 手前の銃
    OptionsOverlay options;   ///< Esc で開く設定画面

    SimState simState;        ///< 自分の動きの状態
    SimWorld simWorld;        ///< シムの世界（床・壁・射撃場の箱）
    WeaponState weapon;       ///< 武器の状態
    float    simAccum = 0.0f; ///< まだ進めていない時間
    uint32_t simTick = 0;

    Target targets[TARGET_COUNT];

    // 記録
    int shots = 0;   ///< 撃った数
    int hits = 0;    ///< 当たった数
    int heads = 0;   ///< そのうち頭に当たった数
    int kills = 0;   ///< 倒した数

    // 見た目と音（GameScene と同じ使い方）
    ShotFeel feel;                ///< 視点の跳ねと照準の開き
    float recoilTimer = 0.0f;     ///< 銃の跳ね上げの残り(s)
    float muzzleTimer = 0.0f;     ///< 銃口の光の残り(s)
    float muzzleRoll = 0.0f;      ///< 銃口の光の向き(rad)。撃つたびに変える
    float hitMarkTimer = 0.0f;    ///< ヒットマーカーの残り(s)
    bool  hitMarkHead = false;    ///< 直近の命中が頭か
    float killTimer = 0.0f;       ///< 倒したときの印の残り(s)
    float footTimer = 0.0f;       ///< 次の足音までの残り(s)
    int   lastStepIndex = 0;      ///< 直前に鳴らした足音の番号。続けて同じ音にしない
    bool  shootReady = false;     ///< 左クリックを1回離した（入ったときに押したままのクリックでは撃たない）
    bool  prevShoot = false;      ///< 前の tick の射撃ボタン。弾切れの音を押した瞬間だけにする
    uint32_t prevReloadEnd = 0;   ///< 前の tick の reloadEndTick。リロードの音を1回だけ鳴らす
    bool  prevReset = true;       ///< F5 を押した瞬間だけ記録を消すため
    bool  finished = false;
    std::string banner;           ///< マッチングを待つ間、上に出す文。空なら出さない（タイトルから入ったとき）
    int   bannerDots = 0;         ///< banner の後ろに付ける点の数
};
