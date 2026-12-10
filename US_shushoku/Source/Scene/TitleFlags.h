/**
 * @file TitleFlags.h
 * @brief タイトルの会場に立てる、風になびく布の旗（質点とバネ）。
 */
#pragma once
#include <vector>
#include <d3d11.h>
#include <wrl/client.h>
#include <SimpleMath.h>

class Graphics;
class Camera;

/**
 * @class TitleFlags
 * @brief 青チームの側（南の壁ぎわ）と赤チームの側（北の壁ぎわ）に2本ずつ、ポールと旗を立てる。
 *        旗は、格子に並べた質点を距離を保つバネ（構造・せん断・曲げ）でつないだ布。ポール側の列は留める。
 *        ベルレ積分で動かし、バネは何回か繰り返して自然な長さへ戻す（Jakobsen の方法）。
 *        重力と、強さと向きがゆっくり揺れる風（突風）でなびく。見た目だけ。TitleStage が持つ
 */
class TitleFlags
{
public:
    /// @brief ポールの形を作り、旗を並べて、少し動かしておく（最初から風になびいた形で出す）
    void Initialize(Graphics& g);
    void Update(float dt);
    /// @brief ポールと旗を描く。影の深度パスでも呼ぶ（壁と床に旗の影が落ちる）
    void Draw(Graphics& g, Camera& camera);

private:
    struct Particle
    {
        DirectX::SimpleMath::Vector3 pos;
        DirectX::SimpleMath::Vector3 prev;    ///< 1つ前の刻みの位置（ベルレ積分は、速さの代わりにこれを持つ）
        DirectX::SimpleMath::Vector3 accel;   ///< この刻みにかかる加速度（重力と風）
        bool pinned = false;                  ///< ポールに留めてある（動かさない）
    };

    struct Spring
    {
        int a, b;
        float rest;        ///< 自然な長さ
        float stiffness;   ///< 1回で戻す割合（1＝ほとんど伸びない。曲げは柔らかく）
    };

    struct Flag
    {
        DirectX::SimpleMath::Vector3 pole;     ///< ポールの根元（床の上）
        DirectX::SimpleMath::Vector4 color;    ///< チームの色
        std::vector<Particle> p;               ///< 行（上から下）× 列（ポールから先へ）
        std::vector<Spring> springs;
    };

    void Build(Flag& f);
    void Step(Flag& f, float h);
    /// @brief 三角形 a・b・c に当たる風で、面の向きに押す
    void AddPressure(Flag& f, int a, int b, int c, float h);
    /// @brief その場所・今の時刻の風（m/s）
    DirectX::SimpleMath::Vector3 WindAt(const DirectX::SimpleMath::Vector3& pos) const;
    /// @brief 旗の模様。row・col は四角（質点の間）の番号
    DirectX::SimpleMath::Vector4 QuadColor(const Flag& f, int row, int col) const;

    std::vector<Flag> flags;
    float time = 0.0f;       ///< 風を揺らす時計
    float stepLeft = 0.0f;   ///< まだ進めていない時間

    Microsoft::WRL::ComPtr<ID3D11Buffer> poleBuffer;    ///< ポールと先の飾り（単位の箱を2つ）
    Microsoft::WRL::ComPtr<ID3D11Buffer> clothBuffer;   ///< 旗の三角形（描くたびに書き換える）
    UINT clothVertexCount = 0;
};
