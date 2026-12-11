/**
 * @file TitleIntro.h
 * @brief 起動したときだけ流す、タイトルのイントロ（23秒）。
 *        暗い会場の上に、4人の端末とサーバーをつなぐ通信の線を描き、公平のための待ち（いちばん遅い人の入力が
 *        着くまで待ってから、全員へ同時に返す）を2回見せる。その後、粒がバネで FAIR ARENA のロゴに集まり、
 *        カメラが3次ベジェで会場へ降りて、そのままタイトルのメニューになる。
 */
#pragma once
#include <vector>
#include <cstdint>
#include <SimpleMath.h>

class Graphics;
class TitleStage;
class AudioManager;

/**
 * @class TitleIntro
 * @brief 見た目は時刻 time（秒）だけで決まる。粒だけは 1/120 秒ずつバネの式で動かす。
 *        3D の会場は TitleStage が描き、ここはそのカメラを動かして、HUD に線・光・字・粒を描く。
 *        飛ばす（クリックか ESC）のは TitleScene が見て、このクラスを消す。
 */
class TitleIntro
{
public:
    static constexpr float LENGTH = 23.0f;   ///< イントロの長さ（秒）

    /// @param stage 背景の試合。カメラを借り、出現地点とモードを読む（イントロの間は止まっている）
    /// @param audio 演出の効果音と曲を鳴らす先
    TitleIntro(Graphics& g, TitleStage& stage, AudioManager& audio);

    /// @brief 時刻を進め、カメラと粒を動かす
    void Update(float dt, Graphics& g);
    /// @brief BeginHUD と EndHUD の間で呼ぶ。通信の線・光・字・粒・ロゴ・飛ばし方の案内
    void DrawHud(Graphics& g);

    bool Finished() const { return time >= LENGTH; }
    /// @brief 会場の上に重ねる黒の濃さ（0〜1）。初めは暗く、カメラが降りるときに明るくする
    float Dim() const;
    /// @brief メニューの濃さ（0〜1）。最後の1秒で出す
    float MenuAlpha() const;

private:
    /// @brief 粒1つ。HUD の座標で動く
    struct Particle
    {
        float x = 0.0f, y = 0.0f;     ///< 位置
        float vx = 0.0f, vy = 0.0f;   ///< 速さ（1秒あたり）
        float ox = 0.0f, oy = 0.0f;   ///< 行き先。ロゴの真ん中からの位置（大きいロゴのとき）
        float born = 0.0f;            ///< 噴き出す時刻
        float detach = 0.0f;          ///< 余りの粒が、ロゴから離れて散る時刻
        int team = 0;                 ///< 初めの色（0 青・1 赤）。だんだん白くなる
        bool extra = false;           ///< ロゴの点より多めに出した粒（最後に散って消える）
        bool kicked = false;          ///< 散るときの一押しをしたか
    };

    /// @brief ロゴの真ん中（HUD）と、大きいロゴに対する倍率。時刻 t で、画面の真ん中からメニューのロゴの位置へ動く
    void LogoTarget(float t, float& cx, float& cy, float& scale) const;
    void ApplyCamera();
    /// @brief prev から今の時刻までに来た出来事の音を鳴らす（通信の音・ロゴの音・曲の始まり）
    void PlaySounds(float prev);
    void StartParticles(float fromX, float fromY);
    void StepParticles(float t);
    float Random();   ///< 0〜1。毎回同じ並びになる（見本と同じ種）

    void DrawNetwork(Graphics& g, const DirectX::XMMATRIX& viewProj);
    void DrawCaption(Graphics& g);
    void DrawLogo(Graphics& g);

    TitleStage& stage;
    AudioManager& audio;
    float time = 0.0f;

    DirectX::SimpleMath::Vector3 terminal[4];       ///< 4人の端末（出現地点の頭の上）
    DirectX::SimpleMath::Vector3 curve[4][41];      ///< 端末からサーバーへの3次ベジェ（40区間に分けた点）
    int team[4] = {};                               ///< 端末のチーム（色）
    DirectX::SimpleMath::Vector3 endPos;            ///< カメラの降り先（背景の試合の、場面の頭の位置）
    DirectX::SimpleMath::Vector3 endLook;           ///< そこから見る点
    float topDist = 30.0f;                          ///< 上から見るときの距離。視野が広いほど近づける

    std::vector<DirectX::XMFLOAT2> logoPoints;      ///< 大きいロゴの字の上の点（ロゴの真ん中から）
    float finalHeight = 0.0f;                       ///< メニューのロゴの高さ
    std::vector<Particle> particles;
    bool started = false;     ///< 粒を作ったか
    float simTime = 0.0f;     ///< 粒の計算が進んだ時刻
    uint64_t seed = 7;
    float serverX = 640.0f;   ///< サーバーの HUD の位置（粒が噴き出す所）
    float serverY = 360.0f;
};
