/**
 * @file TitleLogo.h
 * @brief タイトルのロゴ「FAIR ARENA」の動き（ときどき波のように弾む字と、横切る光の帯）。
 */
#pragma once
#include <vector>
#include <DirectXMath.h>

class Graphics;
class AudioManager;

/**
 * @class TitleLogo
 * @brief ロゴの字ごとにバネを持たせ、ときどき左の字から順に上へはじく（波のように弾んで、揺れながら止まる）。
 *        斜めの光の帯は、ロゴが出てすぐと、その後 CYCLE 秒ごとに字の上を横切る。
 *        字の色・影・帯は Graphics::HudLogoText が描く。TitleScene が持つ
 */
class TitleLogo
{
public:
    /// @brief 時刻を進める。光の帯が横切り始めたら、小さく「キーン」を鳴らす
    void Update(float dt, AudioManager& audio);
    /// @brief 画面の横の真ん中にそろえ、上の端を y にして描く。color の a でロゴの濃さを変える（帯の明るさも合わせる）
    void Draw(Graphics& g, float y, DirectX::XMVECTORF32 color);

private:
    struct Letter
    {
        float lift = 0.0f;     ///< 元の位置からのずれ（HUD の座標。上がマイナス）
        float speed = 0.0f;
        bool kicked = false;   ///< この回の波で、もうはじいた
    };

    std::vector<Letter> letters;
    float time = 0.0f;       ///< 一回り（CYCLE 秒）の中の時刻。ロゴが出たときが 0
    float stepLeft = 0.0f;   ///< バネをまだ進めていない時間
};
