#include "Render/Graphics.h"
#include"Collision/Collision.h"
#include"App/Debug.h"
#include"App/Input.h"
#include"World/Enemy.h"
#include"World/Player.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include"Render/ShaderUtil.h"
#include"App/DevTools.h"
#include<unordered_set>

Graphics::~Graphics()
{
    // ImGui 破棄（生成と逆順）
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

bool Graphics::Initialize(HWND hwnd)
{
    this->hwnd = hwnd;
    // ========================================
    // スワップチェーン設定
    // ========================================

    DXGI_SWAP_CHAIN_DESC sd = {};

    sd.BufferCount = 1;

    sd.BufferDesc.Width = 1280;
    sd.BufferDesc.Height = 720;

    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;

    sd.OutputWindow = hwnd;

    sd.SampleDesc.Count = 1;

    sd.Windowed = TRUE;

    // ========================================
    // DirectX11初期化
    // ========================================

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        0,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &sd,
        swapChain.GetAddressOf(),
        device.GetAddressOf(),
        nullptr,
        context.GetAddressOf());

    if (FAILED(hr))
    {
        return false;
    }

    // ========================================
    // バックバッファ取得
    // ========================================

    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;

    swapChain->GetBuffer(
        0,
        __uuidof(ID3D11Texture2D),
        (void**)backBuffer.GetAddressOf());

    // ========================================
    // RenderTargetView作成
    // ========================================

    device->CreateRenderTargetView(
        backBuffer.Get(),
        nullptr,
        rtv.GetAddressOf());

    // ========================================
    // DepthBuffer生成
    // ========================================

    D3D11_TEXTURE2D_DESC depthDesc = {};

    depthDesc.Width = 1280;
    depthDesc.Height = 720;

    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;

    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;

    depthDesc.SampleDesc.Count = 1;

    depthDesc.BindFlags =
        D3D11_BIND_DEPTH_STENCIL;

    // 深度テクスチャ生成
    device->CreateTexture2D(
        &depthDesc,
        nullptr,
        depthStencilBuffer.GetAddressOf());

    // DepthStencilView生成
    device->CreateDepthStencilView(
        depthStencilBuffer.Get(),
        nullptr,
        dsv.GetAddressOf());


    // ========================================
    // 描画先設定
    // ========================================

    ID3D11RenderTargetView* rtvs[] =
    {
        rtv.Get()
    };

    context->OMSetRenderTargets(
        1,
        rtvs,
        dsv.Get());

    // ========================================
    // Viewport設定
    // ========================================

    D3D11_VIEWPORT vp = {};

    vp.Width = 1280.0f;
    vp.Height = 720.0f;

    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;

    context->RSSetViewports(1, &vp);

    // ========================================
    // シェーダコンパイル
    // ========================================

    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob;
    ShaderUtil::CreateVS(device.Get(), L"VertexShader.hlsl", vertexShader.GetAddressOf(), vsBlob.GetAddressOf());
    ShaderUtil::CreatePS(device.Get(), L"PixelShader.hlsl", pixelShader.GetAddressOf());
    ShaderUtil::CreateVS(device.Get(), L"ShadowVS.hlsl", shadowVS.GetAddressOf());

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    device->CreateInputLayout(layout, 2, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
        inputLayout.GetAddressOf());

    // ========================================
    // 立方体頂点データ
    // ========================================

    Vertex vertices[] =
    {
        // 前面

    { -0.5f,  0.5f, -0.5f, 1,0,0,1 },
    {  0.5f,  0.5f, -0.5f, 0,1,0,1 },
    {  0.5f, -0.5f, -0.5f, 0,0,1,1 },

    { -0.5f,  0.5f, -0.5f, 1,0,0,1 },
    {  0.5f, -0.5f, -0.5f, 0,0,1,1 },
    { -0.5f, -0.5f, -0.5f, 1,1,0,1 },

    // 背面

    { -0.5f,  0.5f, 0.5f, 1,0,1,1 },
    {  0.5f, -0.5f, 0.5f, 0,1,1,1 },
    {  0.5f,  0.5f, 0.5f, 1,1,1,1 },

    { -0.5f,  0.5f, 0.5f, 1,0,1,1 },
    { -0.5f, -0.5f, 0.5f, 0,1,0,1 },
    {  0.5f, -0.5f, 0.5f, 0,1,1,1 },
    };

    // ========================================
    // VertexBuffer設定
    // ========================================

    D3D11_BUFFER_DESC bd = {};

    bd.Usage = D3D11_USAGE_DEFAULT;

    bd.ByteWidth = sizeof(vertices);

    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    // ========================================
    // 頂点データ設定
    // ========================================

    D3D11_SUBRESOURCE_DATA initData = {};

    initData.pSysMem = vertices;

    // ========================================
    // VertexBuffer生成
    // ========================================

    device->CreateBuffer(
        &bd,
        &initData,
        constantBuffer.GetAddressOf());
    // ========================================
    // ConstantBuffer生成
    // ========================================

    D3D11_BUFFER_DESC cbd = {};

    cbd.Usage = D3D11_USAGE_DEFAULT;

    cbd.ByteWidth = sizeof(ConstantBuffer);

    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    device->CreateBuffer(
        &cbd,
        nullptr,
        &constantBuffer);

    // ========================================
    // BlendState
    // ========================================

    D3D11_BLEND_DESC blendDesc = {};

    blendDesc.RenderTarget[0].BlendEnable = TRUE;

    blendDesc.RenderTarget[0].SrcBlend =
        D3D11_BLEND_SRC_ALPHA;

    blendDesc.RenderTarget[0].DestBlend =
        D3D11_BLEND_INV_SRC_ALPHA;

    blendDesc.RenderTarget[0].BlendOp =
        D3D11_BLEND_OP_ADD;

    blendDesc.RenderTarget[0].SrcBlendAlpha =
        D3D11_BLEND_ONE;

    blendDesc.RenderTarget[0].DestBlendAlpha =
        D3D11_BLEND_ZERO;

    blendDesc.RenderTarget[0].BlendOpAlpha =
        D3D11_BLEND_OP_ADD;

    blendDesc.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_ALL;

    device->CreateBlendState(
        &blendDesc,
        blendState.GetAddressOf());

    // ========================================
    // ImGui 初期化（DX11 + Win32 バックエンド）
    // ========================================
    IMGUI_CHECKVERSION();
#if DEV_TOOLS
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange; ///< FPS側のカーソル制御を尊重
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(device.Get(), context.Get());
#endif
    // --- 2D HUD (DirectXTK SpriteBatch/SpriteFont) ---
    spriteBatch = std::make_unique<DirectX::SpriteBatch>(context.Get());
    try
    {
        spriteFont = std::make_unique<DirectX::SpriteFont>(device.Get(), L"assets/Fonts/hud.spritefont");
        // A character missing from the font throws inside DrawString and takes
        // the game down mid-match. Draw '?' instead so a missing glyph only
        // shows up as a wrong character on screen.
        spriteFont->SetDefaultCharacter(L'?');
    }
    catch (const std::exception& e)
    {
        // 文字列は UTF-8 なので、A 版に渡すと CP932 として読まれて化ける。W 版で渡す
        std::string what = e.what();
        MessageBoxW(hwnd, std::wstring(what.begin(), what.end()).c_str(),
            L"hud.spritefont の読み込みに失敗", MB_OK);
        throw;
    }
    // 1x1白テクスチャ：HPバーやクロスヘアなど単色矩形をSpriteBatchで描くため
    {
        uint32_t white = 0xFFFFFFFF;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = 1; td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA srd{}; srd.pSysMem = &white; srd.SysMemPitch = 4;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        device->CreateTexture2D(&td, &srd, tex.GetAddressOf());
        device->CreateShaderResourceView(tex.Get(), nullptr, whiteTex.GetAddressOf());
    }

    // ビネット用テクスチャ：中心が透明、周辺ほど不透明（被弾時に赤く縁取る）
    {
        constexpr int VN = 64;
        std::vector<uint32_t> px(VN * VN);
        for (int y = 0; y < VN; ++y)
            for (int x = 0; x < VN; ++x)
            {
                float fx = (x + 0.5f) / VN * 2.0f - 1.0f;
                float fy = (y + 0.5f) / VN * 2.0f - 1.0f;
                float d = sqrtf(fx * fx + fy * fy) * 0.70710678f;  // 0(中心)?1(隅)
                float a = d * d * d;                               // 中心を広く空ける
                if (a > 1.0f) a = 1.0f;
                uint8_t A = (uint8_t)(a * 255.0f);
                // 全チャンネルAで「乗算済みアルファの白」。色はDraw時のtintで付ける
                px[y * VN + x] = ((uint32_t)A << 24) | ((uint32_t)A << 16) | ((uint32_t)A << 8) | A;
            }

        D3D11_TEXTURE2D_DESC vd = {};
        vd.Width = vd.Height = VN; vd.MipLevels = vd.ArraySize = 1;
        vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; vd.SampleDesc.Count = 1;
        vd.Usage = D3D11_USAGE_IMMUTABLE; vd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA vsd = {}; vsd.pSysMem = px.data(); vsd.SysMemPitch = VN * 4;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> vtex;
        device->CreateTexture2D(&vd, &vsd, vtex.GetAddressOf());
        device->CreateShaderResourceView(vtex.Get(), nullptr, vignetteTex.GetAddressOf());
    }

    // --- シャドウマップ（深度テクスチャ + DSV + SRV + 比較サンプラ + ライト行列CB）---
    {
        D3D11_TEXTURE2D_DESC shd = {};
        shd.Width = shd.Height = SHADOW_SIZE;
        shd.MipLevels = shd.ArraySize = 1;
        shd.Format = DXGI_FORMAT_R32_TYPELESS;   // DSV と SRV の両方から見るため TYPELESS
        shd.SampleDesc.Count = 1;
        shd.Usage = D3D11_USAGE_DEFAULT;
        shd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        device->CreateTexture2D(&shd, nullptr, shadowTex.GetAddressOf());

        D3D11_DEPTH_STENCIL_VIEW_DESC dsd = {};
        dsd.Format = DXGI_FORMAT_D32_FLOAT;
        dsd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(shadowTex.Get(), &dsd, shadowDSV.GetAddressOf());

        D3D11_SHADER_RESOURCE_VIEW_DESC ssd = {};
        ssd.Format = DXGI_FORMAT_R32_FLOAT;
        ssd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        ssd.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(shadowTex.Get(), &ssd, shadowSRV.GetAddressOf());

        // 深度比較サンプラ。範囲外(BORDER=1.0)は「影なし」扱いになる
        D3D11_SAMPLER_DESC smp = {};
        smp.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        smp.BorderColor[0] = smp.BorderColor[1] = smp.BorderColor[2] = smp.BorderColor[3] = 1.0f;
        smp.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        device->CreateSamplerState(&smp, shadowSampler.GetAddressOf());

        D3D11_BUFFER_DESC lbd = {};
        lbd.Usage = D3D11_USAGE_DEFAULT;
        lbd.ByteWidth = sizeof(LightCB);
        lbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        device->CreateBuffer(&lbd, nullptr, lightCB.GetAddressOf());
    }

    return true;
}

bool Graphics::BeginShadowPass()
{
    if (!shadowDSV || !shadowVS) return false;

    using namespace DirectX;

    // 影を落とす方向光。Common.hlsli の LIGHT_DIR と向きを合わせること。
    XMVECTOR dir = XMVector3Normalize(XMVectorSet(0.4f, 0.9f, 0.3f, 0.0f));
    XMVECTOR center = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
    XMVECTOR eye = XMVectorAdd(center, XMVectorScale(dir, 40.0f));

    LightCB lcb;
    lcb.lightView = XMMatrixTranspose(XMMatrixLookAtLH(eye, center, XMVectorSet(0, 1, 0, 0)));
    lcb.lightProj = XMMatrixTranspose(XMMatrixOrthographicLH(60.0f, 60.0f, 1.0f, 100.0f));
    context->UpdateSubresource(lightCB.Get(), 0, nullptr, &lcb, 0, 0);

    // 書き込み先になるので、読み取り側(t0)から外しておく
    ID3D11ShaderResourceView* nullSRV = nullptr;
    context->PSSetShaderResources(0, 1, &nullSRV);

    context->OMSetRenderTargets(0, nullptr, shadowDSV.Get());
    context->ClearDepthStencilView(shadowDSV.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);

    D3D11_VIEWPORT vp = {};
    vp.Width = (float)SHADOW_SIZE; vp.Height = (float)SHADOW_SIZE;
    vp.MinDepth = 0.0f; vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);

    // オブジェクトは slot0 しか触らないので b2 はこのパス中ずっと保持される
    ID3D11Buffer* lb = lightCB.Get();
    context->VSSetConstantBuffers(2, 1, &lb);

    shadowPass = true;
    return true;
}

void Graphics::EndShadowPass()
{
    shadowPass = false;
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());

    D3D11_VIEWPORT vp = {};
    vp.Width = 1280.0f; vp.Height = 720.0f;
    vp.MinDepth = 0.0f; vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);
    // 本描画で影を参照できるようにバインド（深度パス直後がちょうど読める瞬間）
    ID3D11ShaderResourceView* srv = shadowSRV.Get();
    context->PSSetShaderResources(0, 1, &srv);
    ID3D11SamplerState* smp = shadowSampler.Get();
    context->PSSetSamplers(0, 1, &smp);
    ID3D11Buffer* lb = lightCB.Get();
    context->PSSetConstantBuffers(2, 1, &lb);
}

void Graphics::BeginFrame()
{
    // ImGui: 新規フレーム開始（以降 ImGui:: 呼び出しが可能になる）
#if DEV_TOOLS
    // While the game holds the mouse (hidden and clipped for aiming), keep ImGui
    // off the mouse. The hidden cursor still moves inside the window, so a shot
    // fired while it sat over a dev panel dragged its slider (NetSim 200 -> 90).
    // ESC opens the options and releases the mouse; only then can the panels be used.
    ImGuiIO& io = ImGui::GetIO();
    if (Input::IsMouseCaptured()) io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else                          io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
#endif

    // ========================================
    // 画面クリア
    // ========================================

    float clearColor[4] =
    {
        0.1f,
        0.1f,
        0.15f,
        1.0f
    };

    //カラーバッファクリア
    context->ClearRenderTargetView(
        rtv.Get(),
        clearColor);

    // ========================================
    // DepthBufferクリア
    // 毎フレーム初期化必要
    // ========================================
    context->ClearDepthStencilView(
        dsv.Get(),
        D3D11_CLEAR_DEPTH,
        1.0f,
        0);

    //EndFrameでImGui用にnullptrにした深度を毎フレーム戻す
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    // SpriteBatch など2D描画が変更したパイプラインステートを3D用の既定へ戻す。
    context->OMSetDepthStencilState(nullptr, 0);          // 深度テスト有効（既定）
    context->RSSetState(nullptr);                          // ソリッド・背面カリング（既定）
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);// 不透明（既定）
}

void Graphics::Update(float deltaTime,World& world)
{

}



ID3D11Device* Graphics::GetDevice() const
{
    return device.Get();
}

ID3D11DeviceContext* Graphics::GetContext() const
{
    return context.Get();
}

ID3D11VertexShader* Graphics::GetVertexShader() const
{
    return shadowPass ? shadowVS.Get() : vertexShader.Get();
}

ID3D11PixelShader* Graphics::GetPixelShader() const
{
    return shadowPass ? nullptr : pixelShader.Get();   // 深度パスはPS不要
}

ID3D11InputLayout* Graphics::GetInputLayout() const
{
    return inputLayout.Get();
}

ID3D11Buffer* Graphics::GetConstantBuffer() const
{
    return constantBuffer.Get();
}

ID3D11BlendState* Graphics::GetBlendState() const
{
    return blendState.Get();
}

float Graphics::GetAspectRatio() const
{
    return 1280.0f / 720.0f;  // 後で動的
}

void Graphics::BeginHUD()
{
    spriteBatch->Begin();   // 既定: アルファブレンド/リニアクランプ/深度なし
}
void Graphics::EndHUD()
{
    spriteBatch->End();
}
namespace
{
    // HUD strings are UTF-8 (the Japanese ones live in UiText.h) and
    // SpriteFont takes UTF-16. ASCII converts to exactly what it did before.
    // A byte sequence that is not valid UTF-8 becomes U+FFFD, which the font
    // lacks, so it draws as the default '?' rather than throwing.
    std::wstring Utf8ToWide(const std::string& text)
    {
        if (text.empty()) return std::wstring();
        int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
        if (len <= 0) return std::wstring();
        std::wstring w(len, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), &w[0], len);
        return w;
    }

    // フォントに無い文字は '?' で描かれるだけで気づきにくい。UiText.h を変えたのに
    // フォントを作り直し忘れたときのために、文字ごとに最初の1回だけログに出す
    void ReportMissingGlyphs(const DirectX::SpriteFont& font, const std::wstring& w)
    {
        static std::unordered_set<wchar_t> reported;
        for (wchar_t c : w)
        {
            if (font.ContainsCharacter(c) || !reported.insert(c).second) continue;
            char utf8[8] = {};
            WideCharToMultiByte(CP_UTF8, 0, &c, 1, utf8, sizeof(utf8) - 1, nullptr, nullptr);
            char b[128];
            sprintf_s(b, "[Font] missing glyph '%s' (U+%04X): run tools/make_hud_font.ps1",
                utf8, (unsigned)c);
            Debug::Log(b);
        }
    }
}

void Graphics::HudText(const std::string& text, float x, float y,
    DirectX::XMVECTORF32 color, float scale)
{
    std::wstring w = Utf8ToWide(text);
    ReportMissingGlyphs(*spriteFont, w);
    spriteFont->DrawString(spriteBatch.get(), w.c_str(),
        DirectX::XMFLOAT2(x, y), color, 0.0f,
        DirectX::XMFLOAT2(0, 0), scale);
}
void Graphics::HudRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color)
{
    RECT r = { (LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h) };
    spriteBatch->Draw(whiteTex.Get(), r, color);
}

void Graphics::HudQuad(float cx, float cy, float w, float h,
    DirectX::XMVECTORF32 color, float rotation)
{
    // 1x1テクスチャなので scale がそのまま最終サイズ。origin はテクセル中心
    spriteBatch->Draw(whiteTex.Get(), DirectX::XMFLOAT2(cx, cy), nullptr, color,
        rotation, DirectX::XMFLOAT2(0.5f, 0.5f), DirectX::XMFLOAT2(w, h));
}

void Graphics::HudVignette(DirectX::XMVECTORF32 color)
{
    RECT r = { 0, 0, 1280, 720 };
    spriteBatch->Draw(vignetteTex.Get(), r, color);
}
DirectX::XMFLOAT2 Graphics::HudMeasure(const std::string& text, float scale)
{
    std::wstring w = Utf8ToWide(text);
    DirectX::XMVECTOR size = spriteFont->MeasureString(w.c_str());
    return DirectX::XMFLOAT2(DirectX::XMVectorGetX(size) * scale,
        DirectX::XMVectorGetY(size) * scale);
}
void Graphics::DrawTextUI(const std::string& text, int x, int y)
{
    std::wstring w = Utf8ToWide(text);
    ReportMissingGlyphs(*spriteFont, w);
    spriteBatch->Begin();
    spriteFont->DrawString(spriteBatch.get(), w.c_str(),
        DirectX::XMFLOAT2((float)x, (float)y), DirectX::Colors::White);
    spriteBatch->End();
}
void Graphics::HudCrosshair()
{
    const float cx = 640.0f, cy = 360.0f, len = 10.0f, th = 2.0f;
    HudRect(cx - len, cy - th * 0.5f, len * 2, th, DirectX::Colors::White);
    HudRect(cx - th * 0.5f, cy - len, th, len * 2, DirectX::Colors::White);
}

void Graphics::ClearDepth()
{
    context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
}

void Graphics::EndFrame()
{
    

    // ImGui: 描画（RTV をバインドしてからドローデータを発行）
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
#if DEV_TOOLS
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
#endif
    // ========================================
    // バックバッファ表示
    // ========================================

    swapChain->Present(1, 0);
}