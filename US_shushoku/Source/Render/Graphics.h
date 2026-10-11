#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include<DirectXMath.h>
#include<wrl/client.h>
#include<vector>
#include<string>
#include <SpriteBatch.h>
#include <SpriteFont.h>
#include <DirectXColors.h>
#include <memory>
#include<cmath>
#include"Render/ShaderUtil.h"
#include"Collision/Collision.h"

#include"World/Camera.h"
#include"World/World.h"
#include"World/Player.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

class Graphics
{
public:
    ~Graphics();

    bool Initialize(HWND hwnd);

    void BeginFrame();

    void Update(float deltaTime,World& world);


    ID3D11Device* GetDevice() const;
    ID3D11DeviceContext* GetContext() const;
    ID3D11VertexShader* GetVertexShader() const;

    ID3D11PixelShader* GetPixelShader() const;

    ID3D11InputLayout* GetInputLayout() const;

    ID3D11Buffer*GetConstantBuffer() const;

    ID3D11BlendState* GetBlendState() const;

    float GetAspectRatio() const;

    void BeginHUD();
    void EndHUD();
    void HudText(const std::string& text, float x, float y,DirectX::XMVECTORF32 color = DirectX::Colors::White, float scale = 1.0f);
    void HudRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color);
    /// @brief 1x1白テクスチャを中心基準で回転描画する（方向マーカー用）
    void HudQuad(float cx, float cy, float w, float h,
        DirectX::XMVECTORF32 color, float rotation);
    /// @brief 画面周辺が濃くなるビネットを全画面に重ねる（被弾演出用）
    void HudVignette(DirectX::XMVECTORF32 color);

    DirectX::XMFLOAT2 HudMeasure(const std::string& text, float scale = 1.0f);
    void DrawTextUI(const std::string& text, int x, int y);
    void HudCrosshair();

    void ClearDepth();


    void EndFrame();

    // ========================================
    // ConstantBuffer
    // GPUへ行列を送る
    // ========================================
    struct ConstantBuffer
    {
        DirectX::XMMATRIX world;
        DirectX::XMMATRIX view;
        DirectX::XMMATRIX projection;
    };

    /// @brief 影の深度パスを開始する（成功で true）。以後 GetVertexShader は深度用を返す。
    bool BeginShadowPass();
    /// @brief 深度パスを終了し、通常の描画先へ戻す。
    void EndShadowPass();
    bool IsShadowPass() const { return shadowPass; }
    ID3D11ShaderResourceView* GetShadowSRV() const { return shadowSRV.Get(); }
    ID3D11SamplerState* GetShadowSampler() const { return shadowSampler.Get(); }
    ID3D11Buffer* GetLightBuffer() const { return lightCB.Get(); }

    


private:

    // ========================================
    // 頂点構造体
    // ========================================
    struct Vertex
    {
        float x, y, z;
        float r, g, b, a;
    };

    HWND hwnd = nullptr;


    //プレイヤー
    Player player;

private:

    Microsoft::WRL::ComPtr<ID3D11Device>device;

    Microsoft::WRL::ComPtr<ID3D11DeviceContext>context;

    
    Microsoft::WRL::ComPtr<IDXGISwapChain> swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;

    Microsoft::WRL::ComPtr<ID3D11VertexShader>vertexShader;

    Microsoft::WRL::ComPtr<ID3D11PixelShader>pixelShader;

    Microsoft::WRL::ComPtr<ID3D11InputLayout>inputLayout;

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;

    // ConstantBuffer
    Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer;
    
    // ========================================
    // DepthBuffer
    // ========================================

    Microsoft::WRL::ComPtr<ID3D11Texture2D> depthStencilBuffer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv;

    Microsoft::WRL::ComPtr<ID3D11BlendState>blendState;

    std::unique_ptr<DirectX::SpriteBatch> spriteBatch;
    std::unique_ptr<DirectX::SpriteFont>  spriteFont;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> whiteTex; ///< 1x1白：塗り矩形用

    /// @brief b2 に送るライト行列（深度パスと影判定で共用）
    struct LightCB { DirectX::XMMATRIX lightView; DirectX::XMMATRIX lightProj; };

    Microsoft::WRL::ComPtr<ID3D11Texture2D>          shadowTex;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView>   shadowDSV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shadowSRV;
    Microsoft::WRL::ComPtr<ID3D11SamplerState>       shadowSampler;
    Microsoft::WRL::ComPtr<ID3D11VertexShader>       shadowVS;   ///< 共有頂点形式用の深度シェーダ
    Microsoft::WRL::ComPtr<ID3D11Buffer>             lightCB;

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> vignetteTex; ///< 中心0→周辺1のアルファ勾配

    bool shadowPass = false;
    static constexpr UINT SHADOW_SIZE = 2048;

};

