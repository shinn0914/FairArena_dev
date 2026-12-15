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
#include <functional>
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

    /// @brief 描画先（クライアント領域）の 幅÷高さ。3D の投影に使う
    float GetAspectRatio() const;

    /// @brief HUD の座標の大きさ。HUD はすべてこの 16:9 の画面に描き、BeginHUD で実際の画面へ拡大して真ん中に置く
    static constexpr float HUD_W = 1280.0f;
    static constexpr float HUD_H = 720.0f;
    /// @brief 幅 w・高さ h の画面に HUD を縦横比を変えずに収める倍率と左上の位置。
    ///        16:9 でない画面では上下か左右に余りができる（3D は余りにも描く）。カーソルの変換も同じ式を使う
    static void HudFit(float w, float h, float& scale, float& offsetX, float& offsetY);

    void BeginHUD();
    void EndHUD();
    void HudText(const std::string& text, float x, float y,DirectX::XMVECTORF32 color = DirectX::Colors::White, float scale = 1.0f);
    void HudRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color);
    /// @brief 1x1白テクスチャを中心基準で回転描画する（方向マーカー用）
    void HudQuad(float cx, float cy, float w, float h,
        DirectX::XMVECTORF32 color, float rotation);
    /// @brief 画面周辺が濃くなるビネットを全画面に重ねる（被弾演出用）
    void HudVignette(DirectX::XMVECTORF32 color);
    /// @brief 画面全体（HUD の外の余りも含む）を塗る。暗くするときに使う
    void HudFillScreen(DirectX::XMVECTORF32 color);
    /// @brief 正規化デバイス座標（-1〜1、上が +）を HUD の座標へ。3D の位置に印を出すのに使う
    DirectX::XMFLOAT2 NdcToHud(float ndcX, float ndcY) const;
    /// @brief 真ん中が明るく、縁へ行くほど消える丸い光を (cx, cy) に描く（半径 radius）。
    ///        色の a を 0 にすると、下の色に光を足す（重なるほど明るくなる）
    void HudGlow(float cx, float cy, float radius, DirectX::XMVECTORF32 color);
    /// @brief 文字列を大きさ scale で描いたときの、字の上にある点を step ごとに拾う（文字列の左上が 0,0）。
    ///        粒を字の形に集めるのに使う。画面の外に一度描いて読み戻すので、BeginHUD の外で1回だけ呼ぶ
    std::vector<DirectX::XMFLOAT2> HudTextPoints(const std::string& text, float scale, float step);
    /// @brief タイトルのロゴ用の文字。字の上から下へ、白から青みがかった銀へ色を変え（金属の板のように）、
    ///        斜めの光の帯を字の形の上にだけ重ねる。右下に薄い影もつける。lifts[i] で i 番目の字だけを上下にずらせる（空なら並べたまま）。
    ///        shineX は帯の真ん中の位置（HUD の座標）、shine は帯の明るさ（0 で光らない）。
    ///        BeginHUD と EndHUD の間で呼ぶ（中で HUD の描き方を一度切り替えて、元に戻す）
    void HudLogoText(const std::string& text, float x, float y, DirectX::XMVECTORF32 color, float scale,
        const std::vector<float>& lifts, float shineX, float shine);
    /// @brief 板（左上 x, y・幅 w・高さ h）を描き、ロゴと同じ斜めの光の帯を板の上にだけ通す（タイトルのモードのカード）。
    ///        位置は小数のまま描くので、少しずつ大きさを変えてもガタつかない。shineX は帯の真ん中（HUD の座標）、shine は帯の明るさ（0 なら板だけ）。
    ///        BeginHUD と EndHUD の間で呼ぶ（中で HUD の描き方を一度切り替えて、元に戻す）
    void HudShineRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color, float shineX, float shine);

    DirectX::XMFLOAT2 HudMeasure(const std::string& text, float scale = 1.0f);
    void DrawTextUI(const std::string& text, int x, int y);
    /// @brief 照準。4本の線で、gap は真ん中から線までのすき間（HUD の座標）。走ると開く（Scene/ShotFeel.h）
    void HudCrosshair(float gap = 4.0f);

    void ClearDepth();


    void EndFrame();

    /// @brief 内蔵の GPU で動かす（試験用の --igpu）。Initialize の前に呼ぶ
    void PreferIntegratedGpu() { integratedGpu = true; }
    /// @brief 垂直同期を切り替える。切ると、フレームの間隔がそのまま1フレームに掛かる時間になる（重さの計測用）
    void SetVsync(bool on) { vsync = on; }
    /// @brief 前のフレームの表示（Present）で待った時間（ミリ秒）。描画の時間から引くのに使う
    double GetPresentMs() const { return presentMs; }
    /// @brief 描画に使っている GPU の名前（例：NVIDIA GeForce RTX 3050）。取れなければ空
    const std::string& GetAdapterName() const { return adapterName; }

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

    UINT width = 0;    ///< バックバッファの大きさ（クライアント領域と同じ）
    UINT height = 0;

    /// @brief バックバッファの大きさで、描画先・深度バッファ・ビューポートを作る
    void CreateSizeDependentResources();
    /// @brief クライアント領域の大きさが変わっていたら、バックバッファを作り直す。BeginFrame から呼ぶ
    void ResizeIfNeeded();
    /// @brief 描画先と同じ大きさのビューポートにする
    void SetMainViewport();
    /// @brief HUD の座標を実際の画面へ移す行列（HudFit の倍率と位置）
    DirectX::XMMATRIX HudTransform() const;
    /// @brief 画面全体を HUD の座標で表した矩形。16:9 でなければ 0〜1280・0〜720 の外へはみ出す
    RECT HudScreenRect() const;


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
    std::unique_ptr<DirectX::SpriteFont>  logoFont;   ///< タイトルのロゴ（HudLogoText）だけに使う大きいフォント。無ければ spriteFont を引き伸ばして描く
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
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> glowTex;     ///< 中心1→縁0 の丸い光（HudGlow）
    Microsoft::WRL::ComPtr<ID3D11PixelShader> logoPS;   ///< ロゴの文字（HudLogoText）：色の変化と光の帯
    Microsoft::WRL::ComPtr<ID3D11Buffer>      logoCB;   ///< その帯の位置など（LogoParams）
    /// @brief ロゴのシェーダーへ渡す値。LogoPS.hlsl の LogoBuffer と同じ並び（すべて画面のピクセル）
    struct LogoParams { float bandX, bandY, bandWidth, bandStrength, bandSlant, textTop, textBottom, pad; };
    /// @brief ロゴのシェーダーに p を渡して、draw の中で描く HUD をそのシェーダーで描き、元の描き方に戻す（HudLogoText・HudShineRect）
    void DrawWithLogoShader(const LogoParams& p, const std::function<void()>& draw);

    bool shadowPass = false;
    static constexpr UINT SHADOW_SIZE = 2048;

    bool   vsync = true;        ///< 垂直同期。重さを測るときだけ切る（--novsync）
    bool   integratedGpu = false;   ///< 内蔵の GPU を選ぶ（--igpu）
    double presentMs = 0.0;     ///< 前のフレームの表示（Present）で待った時間
    std::string adapterName;    ///< 描画に使っている GPU の名前

};

