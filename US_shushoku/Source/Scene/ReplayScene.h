#pragma once
#include <string>
#include "Scene/Scene.h"
#include "Scene/TitleEffects.h"
#include "World/World.h"
#include "World/Camera.h"
#include "Render/Model.h"
#include "Network/ReplayData.h"
#include "Network/MatchRecords.h"
class Graphics;
class AudioManager;

/**
 * @class ReplayScene
 * @brief リプレイの再生（R3b）。戦績の画面で選んだ試合を、サーバーが記録した毎 tick の全員の見た目から描き直す。
 *        再生の時刻は自分で進める（止める・5秒飛ばす・0.25〜4倍）。記録は 60 tick/秒なので、tick の間は前後を補間する。
 *        視点は 1〜4 でその人の目（観戦と同じ）、F で自由なカメラ。下の時間の帯はラウンドとキルの印つきで、クリックで飛べる。
 *        Esc で戦績の画面へ戻る（一覧と選んでいた試合はそのまま）。
 *        R3c：V で「その人に見えていたもの」（画面に出していた tick の申告の所に、ほかの人を描く。本当の位置は光の印）。
 *        --replay=<ファイル> で開いたとき（管理者）だけ、検知を時間の帯・キルログ・席に出す。Esc でタイトルへ
 */
class ReplayScene : public Scene
{
public:
    /// @param fromFile --replay=<ファイル> で開いた（試合の表は無い。検知を出し、Esc でタイトルへ）
    ReplayScene(Graphics& g, AudioManager& audio, ReplayData::Match&& match, const MatchRecords::Detail& detail, bool fromFile = false);
    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override { return finished; }
    SceneType GetNextScene() const override { return fromFile ? SceneType::Title : SceneType::Records; }

private:
    /// @brief 再生の時刻を ms へ動かす（飛ばしたときは、弾と薬莢を消して、走る動きに数えない）
    void Seek(double ms);
    /// @brief 今の時刻の全員の姿を置く（前後の tick を補間する）
    void ApplyPose(bool jumped);
    /// @brief 前の tick から今の tick までに撃った弾・音を出す
    void PlayShots(size_t from, size_t to);
    void PlaySteps(float dt);
    void UpdateCamera();
    void HandleInput(float dt);

    void DrawHud(Graphics& g, float mx, float my);
    void DrawSeats(Graphics& g);
    void DrawKillFeed(Graphics& g);
    void DrawTimeline(Graphics& g, float mx, float my);

    /// @brief 手前の銃の銃口（GameScene::MuzzleWorldPos と同じ式）
    DirectX::SimpleMath::Vector3 ViewMuzzle() const;
    std::string NameOf(int seat) const;
    bool IsAlly(int seat) const;
    float TimelineX(double ms) const;
    /// @brief カーソルの下の検知の印（時間の帯の下。無ければ -1）
    int DetectionAt(float mx, float my) const;

    AudioManager& audio;
    ReplayData::Match match;
    MatchRecords::Detail detail;
    World world;
    Camera camera;
    TitleEffects effects;   ///< 撃ったときの薬莢と火花
    Model viewModel;        ///< その人の目で見ているときの銃

    GameMode mode = GameMode::Duel;
    int seats = 0;
    int mySeat = -1;            ///< 自分の席（戦績の表の「自分」）
    double nowMs = 0.0;         ///< 再生している時刻（試合の始まりからの ms）
    double startMs = 0.0;       ///< 最初の tick
    size_t lastFrame = 0;       ///< 弾と音を出し終えた tick
    bool paused = false;
    int speedIndex = 2;         ///< SPEEDS の番号（2 が 1倍）
    int viewSeat = 0;           ///< 誰の目で見るか（-1 は自由なカメラ）
    DirectX::SimpleMath::Vector3 freePos;
    float freeYaw = 0.0f, freePitch = -0.5f;
    float recoil = 0.0f;        ///< 銃の跳ね上げの残り(s)
    float stepTimer[MAX_PLAYERS] = {};
    int lastStep = 0;
    bool dragging = false;      ///< 時間の帯を押したまま動かしている
    bool prevClick = false;
    float age = 0.0f;
    bool finished = false;

    // R3c
    bool fromFile = false;      ///< --replay=<ファイル> で開いた（管理者）
    bool seen = false;          ///< 「その人に見えていたもの」を出す
    int seenMs = -1;            ///< 見えていたものが今より何 ms 前か（-1 は出していない）
    DirectX::SimpleMath::Vector3 truePos[MAX_PLAYERS];   ///< 本当の位置（見えていたものを出しているときの光の印）
    bool trueAlive[MAX_PLAYERS] = {};
    int detectCount[MAX_PLAYERS] = {};   ///< 席ごとの検知の数
};
