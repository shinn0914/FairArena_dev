/**
 * @file Sky.h
 * @brief スカイドーム。カメラを中心にした球の内側に、空の色・太陽・雲をシェーダーで描く。
 */
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include "World/Camera.h"

class Graphics;

/// @brief 空の球。シーンでいちばん先に、深度を読まず書かずに描くので、どの物よりも奥に見える。
///        球はいつもカメラの位置に置く（どこへ歩いても、空は遠いまま）。影は落とさない。
///        太陽の向きは、影を落とす光（Common.hlsli の LIGHT_DIR）と同じにしてある。
///        シェーダーと球は全体で1つ（static）。
class Sky
{
public:
    /// @brief シェーダーと球を用意する。何度呼んでも初回だけ効く
    static void Initialize(Graphics& graphics);

    /// @brief 空を描く。シーンのほかの物より先に呼ぶこと（影の深度パスの中では何もしない）
    static void Draw(Graphics& graphics, Camera& camera);

private:
    static Microsoft::WRL::ComPtr<ID3D11Buffer>            s_vb;
    static Microsoft::WRL::ComPtr<ID3D11Buffer>            s_ib;
    static Microsoft::WRL::ComPtr<ID3D11VertexShader>      s_vs;
    static Microsoft::WRL::ComPtr<ID3D11PixelShader>       s_ps;
    static Microsoft::WRL::ComPtr<ID3D11InputLayout>       s_layout;
    static Microsoft::WRL::ComPtr<ID3D11DepthStencilState> s_noDepth;
    static Microsoft::WRL::ComPtr<ID3D11RasterizerState>   s_noCull;
    static UINT s_indexCount;
    static bool s_ready;
};
