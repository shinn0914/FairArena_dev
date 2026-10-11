/**
 * @file Billboard.h
 * @brief カメラを向く加算合成のクアッド。マズルフラッシュなどの発光演出に使う。
 */
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include "World/Camera.h"

class Graphics;

/// @brief テクスチャを持たず、中心が明るく外周が消える発光クアッドを描く。
///        シェーダと頂点バッファは全インスタンスで共有する（static）。
class Billboard
{
public:
    /// @brief シェーダと頂点バッファを用意する。何度呼んでも初回だけ効く。
    static void Initialize(Graphics& graphics);

    /// @brief ワールド座標 pos に発光クアッドを1枚描く。
    /// @param size  一辺のワールド単位での大きさ
    /// @param color rgb=光の色 / a=強さ
    /// @param roll  面内の回転(rad)。撃つたびに変えると同じ絵に見えない
    static void Draw(Graphics& graphics, Camera& camera,
        const DirectX::XMFLOAT3& pos, float size,
        const DirectX::XMFLOAT4& color, float roll = 0.0f);

    /// @brief 線分 a→b に沿って伸びるクアッドを1枚描く（円筒ビルボード）。曳光弾に使う。
    ///        長い軸は世界座標の a→b に固定し、その軸まわりにだけカメラを向く。
    /// @param width 線の太さ（ワールド単位）
    /// @param color rgb=光の色 / a=強さ
    static void DrawStretched(Graphics& graphics, Camera& camera,
        const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b,
        float width, const DirectX::XMFLOAT4& color);

private:
    struct BVertex { float x, y, z; float u, v; float r, g, b, a; };

    static Microsoft::WRL::ComPtr<ID3D11Buffer>            s_vb;
    static Microsoft::WRL::ComPtr<ID3D11VertexShader>      s_vs;
    static Microsoft::WRL::ComPtr<ID3D11PixelShader>       s_ps;
    static Microsoft::WRL::ComPtr<ID3D11InputLayout>       s_layout;
    static Microsoft::WRL::ComPtr<ID3D11BlendState>        s_additive;
    static Microsoft::WRL::ComPtr<ID3D11DepthStencilState> s_noWrite;
    static Microsoft::WRL::ComPtr<ID3D11RasterizerState>   s_noCull;
    static bool s_ready;
};