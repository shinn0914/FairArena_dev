/**
 * @file TitleStage.h
 * @brief タイトルの背景。記録した本物の試合（assets/Demo/title.fadm）を、会場・空・影と一緒に流し続ける。
 */
#pragma once
#include <vector>
#include "World/World.h"
#include "World/Camera.h"
#include "Network/DemoFile.h"
#include "Net/Packets.h"
#include "Scene/TitleEffects.h"
#include "Scene/TitleFlags.h"

class Graphics;
class AudioManager;

/**
 * @class TitleStage
 * @brief 記録した試合を、届いた時刻のとおりに相手（RemotePlayer）へ渡して流す。試合と同じ補間で動く。
 *        1ラウンドを1つの場面にし、ラウンドの終わりで暗くして次のラウンドへつなぐ（最後まで行ったら最初へ）。
 *        カメラは撃ち合っている人たちの方を見て、その周りを曲線（Catmull-Rom）のレールに沿って回る。レールは場面ごとに変える。
 *        SceneManager が1つだけ持つ（タイトルへ戻るたびに、モデルや記録を読み直さないため）
 */
class TitleStage
{
public:
    TitleStage(Graphics& g, AudioManager& audio);

    /// @brief タイトルに入り直したとき。次のラウンドから、暗いところから始める
    void Restart();

    void Update(float dt);
    /// @brief 旗だけ動かす。イントロの間は試合を止めておくが、旗は風になびかせておく（TitleScene が呼ぶ）
    void UpdateFlags(float dt) { flags.Update(dt); }

    /// @brief 3D を描く（影・空・会場・旗・プレイヤー・弾・銃口の光・薬莢と火花）。HUD はこの後で TitleScene が描く
    void Draw(Graphics& g);

    /// @brief 場面のつなぎ目で画面を暗くする量（0〜1）。TitleScene が HUD で黒を重ねる
    float Darkness() const { return darkness; }

    /// @brief 起動したときのイントロ（TitleIntro）が、このカメラを動かす。イントロの間は Update を呼ばず、ラウンドの頭で待たせる
    Camera& GetCamera() { return camera; }
    /// @brief カメラが見ている点。イントロのカメラは、最後に場面の頭の位置からここを見る
    DirectX::SimpleMath::Vector3 LookAtPoint() const { return lookAt; }
    /// @brief slot 番の人の出現地点（足元）。記録が読めないときは真ん中
    DirectX::SimpleMath::Vector3 SpawnOf(int slot) const;
    /// @brief 記録した試合のモード（イントロで、チームの色を分けるのに使う）
    GameMode Mode() const { return mode; }
    /// @brief イントロの後：暗いところからではなく、すぐに見せる。カメラも場面の頭の位置へ戻す（イントロを飛ばしたとき用）
    void SkipFadeIn();

private:
    /// @brief 1ラウンド分。packets の [first, last] を流す。時刻は記録の頭からの ms
    struct Round
    {
        size_t first = 0;
        size_t last = 0;
        uint32_t startMs = 0;
        uint32_t endMs = 0;
    };

    void LoadDemo(Graphics& g);
    void BeginRound(int index);
    void Apply(const DemoFile::Packet& p);
    void UpdateCamera(float dt);
    /// @brief 足音と着弾音を、銃声よりずっと小さく鳴らす（GameScene と同じ鳴らし方）
    void PlayStepsAndImpacts(float dt);

    AudioManager& audio;
    World world;
    Camera camera;
    TitleEffects effects;   ///< 撃ったときの薬莢と火花
    TitleFlags flags;       ///< 両チームの側に立てる、風になびく旗

    std::vector<DemoFile::Packet> packets;
    std::vector<Round> rounds;
    MapDataPacket map{};
    bool hasMap = false;
    GameMode mode = GameMode::Team;

    int roundIndex = 0;      ///< 流しているラウンド
    int shot = 0;            ///< 何番目の場面か。カメラのレールを場面ごとに変えるのに使う
    size_t next = 0;         ///< 次に渡すパケット
    float playMs = 0.0f;     ///< 記録の上での今の時刻(ms)
    float sceneTime = 0.0f;  ///< 場面の頭からの秒数
    float sceneLength = 1.0f;   ///< 場面の長さ(秒)。レールをこの間に端から端まで動く
    float endTimer = -1.0f;  ///< ラウンドの終わりに着いてからの秒数（着くまでは -1）
    float darkness = 1.0f;   ///< 場面のつなぎ目の暗さ（0〜1）

    // カメラ
    DirectX::SimpleMath::Vector3 rail[6];    ///< レールの通り道（Catmull-Rom の制御点。見ている点からの位置）
    DirectX::SimpleMath::Vector3 lookAt;     ///< 見ている点（なめらかに追う）
    float heat[MAX_PLAYERS] = {};            ///< 撃っている度合い。撃つたびに増え、少しずつ冷める
    float closeIn = 0.0f;                    ///< 撃ち合いに寄る量（0〜1）
    float pullBack = 1.0f;                   ///< 離れている人まで入れるために引く量（1〜2倍）

    // 音
    float stepTimer[MAX_PLAYERS] = {};       ///< 次の足音までの秒数（席ごと）。0＝止まっている
    int lastStep = 0;                        ///< 直前に鳴らした足音の番号（0〜4）。同じ音を続けないため
};
