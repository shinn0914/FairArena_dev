#include "Render/Graphics.h"
#include"Collision/Collision.h"
#include"App/Debug.h"
#include"App/GameSettings.h"
#include"App/Input.h"
#include"World/Enemy.h"
#include"World/Player.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include"Render/ShaderUtil.h"
#include"App/DevTools.h"
#include"App/PerfLog.h"
#include<unordered_set>
#include<dxgi1_6.h>

Graphics::~Graphics()
{
    // ImGui 破棄（生成と逆順）。作るのは開発用のときだけなので、片付けも同じ条件にする
    // （Release で作っていない物を片付けると、閉じるときに落ちていた）
#if DEV_TOOLS
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
#endif
}

bool Graphics::Initialize(HWND hwnd)
{
    this->hwnd = hwnd;
    // ========================================
    // スワップチェーン設定
    // ========================================

    DXGI_SWAP_CHAIN_DESC sd = {};

    sd.BufferCount = 2;   // フリップモデルは2枚以上

    // 0 にすると、ウィンドウのクライアント領域の大きさで作られる（ウィンドウと全画面で違う）
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;

    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;

    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;

    sd.OutputWindow = hwnd;

    sd.SampleDesc.Count = 1;

    // 排他的な全画面は使わない。全画面は、画面と同じ大きさの枠なしのウィンドウで行う（Window.cpp）
    sd.Windowed = TRUE;

    // フリップモデル。枠なしの全画面で DWM の合成を通らずに画面へ出せる（排他的な全画面と同じ遅れになる）
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    // ========================================
    // DirectX11初期化
    // ========================================

    // GPU が2つある機械（内蔵と外付けを持つノート PC）では、性能の高い方を選ぶ。
    // 何も指定しないと1番目（多くは内蔵）で動き、描画が画面の速さに間に合わない。
    // 選べなければ（古い Windows など）今までどおり既定の GPU で作る
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    {
        Microsoft::WRL::ComPtr<IDXGIFactory6> factory6;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(factory6.GetAddressOf()))))
        {
            if (FAILED(factory6->EnumAdapterByGpuPreference(0,
                integratedGpu ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(adapter.ReleaseAndGetAddressOf()))))
                adapter.Reset();
        }
    }

    // アダプターを渡すときは、種類を UNKNOWN にする決まり（HARDWARE のままだと失敗する）
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        adapter.Get(),
        adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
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

    // DXGI は Alt+Enter で排他的な全画面に切り替えようとする。使わないので切る（Alt+Enter は Window.cpp で ウィンドウ ↔ 全画面）
    {
        Microsoft::WRL::ComPtr<IDXGIFactory> factory;
        if (SUCCEEDED(swapChain->GetParent(__uuidof(IDXGIFactory), (void**)factory.GetAddressOf())))
            factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    // どの GPU で動いているかを覚える。重さを測るとき、内蔵と外付けを取り違えないようにログへ出す
    {
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter> used;
        DXGI_ADAPTER_DESC desc = {};
        if (SUCCEEDED(device.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(used.GetAddressOf()))
            && SUCCEEDED(used->GetDesc(&desc)))
        {
            char name[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
            adapterName = name;

            // 描画をまだ選んでいなければ、専用のメモリーが 1GB 無い GPU（内蔵）は「速い」で始める
            unsigned char& mode = GameSettings::Get().graphicsMode;
            if (mode == GameSettings::GRAPHICS_COUNT)
                mode = (desc.DedicatedVideoMemory < (1u << 30)) ? GameSettings::GRAPHICS_FAST : GameSettings::GRAPHICS_HIGH;
        }
    }

    // バックバッファ・深度バッファ・ビューポート（大きさが変わったら ResizeIfNeeded で作り直す）
    CreateSizeDependentResources();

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
        // フォントに無い文字は DrawString の中で例外になり、試合中にゲームが落ちる。
        // 代わりに '?' を描いて、無い文字は画面で違う文字に見えるだけにする。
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
    // ロゴ専用の大きいフォント（tools\make_logo_font.ps1 で作る）。HUD の字（大きさ 32）をロゴの大きさまで引き伸ばすと
    // 縁がぼやけてガタつくので、128 で作ってある。読めなくても、HUD の字で描けるので止めない
    try
    {
        logoFont = std::make_unique<DirectX::SpriteFont>(device.Get(), L"assets/Fonts/logo.spritefont");
        logoFont->SetDefaultCharacter(L'?');
    }
    catch (const std::exception&)
    {
        Debug::Log("[Font] logo.spritefont を読めないので、ロゴは HUD の字で描く");
    }
    // タイトルのロゴの文字（HudLogoText）のシェーダーと、帯の位置などを渡す定数バッファ。作れなければ、ふつうの白い字で描く
    ShaderUtil::CreatePS(device.Get(), L"LogoPS.hlsl", logoPS.GetAddressOf());
    {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(LogoParams);
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        device->CreateBuffer(&bd, nullptr, logoCB.GetAddressOf());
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

    // 光のテクスチャ：中心が不透明、縁へまっすぐ薄くなって透明（HudGlow。タイトルのイントロの光）
    {
        constexpr int GN = 64;
        std::vector<uint32_t> px(GN * GN);
        for (int y = 0; y < GN; ++y)
            for (int x = 0; x < GN; ++x)
            {
                float fx = (x + 0.5f) / GN * 2.0f - 1.0f;
                float fy = (y + 0.5f) / GN * 2.0f - 1.0f;
                float a = 1.0f - sqrtf(fx * fx + fy * fy);   // 1(中心)→0(縁)
                if (a < 0.0f) a = 0.0f;
                uint8_t A = (uint8_t)(a * 255.0f);
                px[y * GN + x] = ((uint32_t)A << 24) | ((uint32_t)A << 16) | ((uint32_t)A << 8) | A;
            }

        D3D11_TEXTURE2D_DESC gd = {};
        gd.Width = gd.Height = GN; gd.MipLevels = gd.ArraySize = 1;
        gd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; gd.SampleDesc.Count = 1;
        gd.Usage = D3D11_USAGE_IMMUTABLE; gd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA gsd = {}; gsd.pSysMem = px.data(); gsd.SysMemPitch = GN * 4;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> gtex;
        device->CreateTexture2D(&gd, &gsd, gtex.GetAddressOf());
        device->CreateShaderResourceView(gtex.Get(), nullptr, glowTex.GetAddressOf());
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

void Graphics::CreateSizeDependentResources()
{
    // 大きさはスワップチェーンから読む（ResizeBuffers に失敗したときも、いまの大きさで作れる）
    DXGI_SWAP_CHAIN_DESC desc = {};
    swapChain->GetDesc(&desc);
    width = desc.BufferDesc.Width;
    height = desc.BufferDesc.Height;

    // バックバッファ → RenderTargetView
    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)backBuffer.GetAddressOf());
    device->CreateRenderTargetView(backBuffer.Get(), nullptr, rtv.GetAddressOf());

    // 深度バッファ。バックバッファと同じ大きさにする
    D3D11_TEXTURE2D_DESC depthDesc = {};
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    device->CreateTexture2D(&depthDesc, nullptr, depthStencilBuffer.GetAddressOf());
    device->CreateDepthStencilView(depthStencilBuffer.Get(), nullptr, dsv.GetAddressOf());

    context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    SetMainViewport();

    char b[64];
    sprintf_s(b, "[Graphics] back buffer %ux%u", width, height);
    Debug::Log(b);
}

void Graphics::ResizeIfNeeded()
{
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    const UINT w = (UINT)(rc.right - rc.left);
    const UINT h = (UINT)(rc.bottom - rc.top);
    // 最小化の間は 0 になる。0 では作れないので、前の大きさのまま描き続ける
    if (w == 0 || h == 0 || (w == width && h == height)) return;

    // バックバッファを指しているものを全部外してから ResizeBuffers（残っていると失敗する）
    context->OMSetRenderTargets(0, nullptr, nullptr);
    rtv.Reset();
    dsv.Reset();
    depthStencilBuffer.Reset();
    context->Flush();

    if (FAILED(swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)))
        Debug::Log("[Graphics] ResizeBuffers failed");
    CreateSizeDependentResources();
}

void Graphics::SetMainViewport()
{
    D3D11_VIEWPORT vp = {};
    vp.Width = (float)width;
    vp.Height = (float)height;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);
}

bool Graphics::BeginShadowPass()
{
    if (!shadowDSV || !shadowVS) return false;

    using namespace DirectX;

    // 影を落とす方向光。Common.hlsli の LIGHT_DIR と向きを合わせること。
    XMVECTOR dir = XMVector3Normalize(XMVectorSet(0.55f, 0.7f, 0.4f, 0.0f));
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
    SetMainViewport();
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
    // ウィンドウ ↔ 全画面の切り替えや、枠を引っ張っての大きさ変えに、描画の大きさを合わせる
    ResizeIfNeeded();

    // ImGui: 新規フレーム開始（以降 ImGui:: 呼び出しが可能になる）
#if DEV_TOOLS
    // ゲームがマウスを握っている間（狙うために隠して窓の中に閉じ込めている間）は、
    // ImGui にマウスを渡さない。隠れたカーソルも窓の中では動いているので、開発用の
    // パネルの上にあるときに撃つと、スライダーが動いてしまった（NetSim 200 → 90）。
    // ESC でオプションを開くとマウスが放され、そのときだけパネルを使える。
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
    return (height > 0) ? (float)width / (float)height : HUD_W / HUD_H;
}

void Graphics::HudFit(float w, float h, float& scale, float& offsetX, float& offsetY)
{
    scale = (w / HUD_W < h / HUD_H) ? w / HUD_W : h / HUD_H;
    offsetX = (w - HUD_W * scale) * 0.5f;
    offsetY = (h - HUD_H * scale) * 0.5f;
}

DirectX::XMMATRIX Graphics::HudTransform() const
{
    float s, ox, oy;
    HudFit((float)width, (float)height, s, ox, oy);
    return DirectX::XMMatrixScaling(s, s, 1.0f) * DirectX::XMMatrixTranslation(ox, oy, 0.0f);
}

RECT Graphics::HudScreenRect() const
{
    float s, ox, oy;
    HudFit((float)width, (float)height, s, ox, oy);
    return RECT{ (LONG)floorf(-ox / s), (LONG)floorf(-oy / s),
        (LONG)ceilf(((float)width - ox) / s), (LONG)ceilf(((float)height - oy) / s) };
}

void Graphics::BeginHUD()
{
    // HUD は 1280x720 の座標のまま描き、ここで実際の画面へ拡大して真ん中に置く
    // 既定: アルファブレンド/リニアクランプ/深度なし
    spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, nullptr, nullptr, nullptr, nullptr, nullptr, HudTransform());
}
void Graphics::EndHUD()
{
    spriteBatch->End();
}
namespace
{
    // HUD の文字列は UTF-8（日本語のものは UiText.h にある）で、SpriteFont は
    // UTF-16 を受け取る。ASCII は前とまったく同じ文字に変わる。
    // UTF-8 として正しくないバイト列は U+FFFD になり、フォントに無いので、
    // 例外にならずに既定の '?' で描かれる。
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
void Graphics::HudLogoText(const std::string& text, float x, float y, DirectX::XMVECTORF32 color, float scale,
    const std::vector<float>& lifts, float shineX, float shine)
{
    const std::wstring w = Utf8ToWide(text);
    if (w.empty()) return;
    // ロゴ専用のフォントがあれば、それで描く。行の高さの比で縮めて HUD の字と同じ大きさにするので、scale は HUD の字の倍率のまま
    DirectX::SpriteFont* font = logoFont ? logoFont.get() : spriteFont.get();
    const float fs = scale * spriteFont->GetLineSpacing() / font->GetLineSpacing();
    ReportMissingGlyphs(*font, w);

    // 1字ずつの位置。SpriteFont が文字列を描くときと同じ並べ方（字の左の余白を足し、字の幅と送りの分だけ右へ）。
    // 1字だけで描くと、SpriteFont は左の余白をもう一度足すので、その分を引いておく
    std::vector<float> xs;
    float pen = 0.0f;
    for (wchar_t c : w)
    {
        const DirectX::SpriteFont::Glyph* gl = font->FindGlyph(c);
        pen = (std::max)(0.0f, pen + gl->XOffset);
        xs.push_back(x + (pen - (std::max)(0.0f, gl->XOffset)) * fs);
        pen += (float)(gl->Subrect.right - gl->Subrect.left) + gl->XAdvance;
    }
    auto drawLetters = [&](float dx, float dy, DirectX::FXMVECTOR c, bool lifted)
        {
            for (size_t i = 0; i < w.size(); ++i)
            {
                const wchar_t one[2] = { w[i], L'\0' };
                const float lift = (lifted && i < lifts.size()) ? lifts[i] : 0.0f;
                font->DrawString(spriteBatch.get(), one, DirectX::XMFLOAT2(xs[i] + dx, y + dy + lift), c,
                    0.0f, DirectX::XMFLOAT2(0.0f, 0.0f), fs);
            }
        };

    // 影：少し右下に、薄い黒で。字が弾んでも影はその場に残す（字が浮いたように見える）
    drawLetters(1.2f * scale, 1.5f * scale, DirectX::XMVectorSet(0.0f, 0.0f, 0.0f, 0.45f * color.f[3]), false);
    if (!logoPS || !logoCB)
    {
        drawLetters(0.0f, 0.0f, color, true);
        return;
    }

    // 帯の位置と、字の上下の端（最初の字の高さ）を、HUD の座標から実際の画面のピクセルへ（シェーダーは画面の位置で色を決める）
    float s, ox, oy;
    HudFit((float)width, (float)height, s, ox, oy);
    const DirectX::SpriteFont::Glyph* cap = font->FindGlyph(w[0]);
    const float top = y + cap->YOffset * fs;
    const float bottom = top + (float)(cap->Subrect.bottom - cap->Subrect.top) * fs;
    LogoParams p = {};
    p.bandX = ox + shineX * s;
    p.bandY = oy + (top + bottom) * 0.5f * s;
    p.bandWidth = 14.0f * scale * s;
    p.bandStrength = shine;
    p.bandSlant = 0.8f;
    p.textTop = oy + top * s;
    p.textBottom = oy + bottom * s;
    DrawWithLogoShader(p, [&] { drawLetters(0.0f, 0.0f, color, true); });
}
void Graphics::HudShineRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color, float shineX, float shine)
{
    if (!logoPS || !logoCB || shine <= 0.0f)
    {
        HudQuad(x + w * 0.5f, y + h * 0.5f, w, h, color, 0.0f);
        return;
    }
    // 帯の位置と板の上下の端を、HUD の座標から実際の画面のピクセルへ（HudLogoText と同じ）。
    // 色の変化（上から下へ白→銀）は板の色に掛かるので、黒い板では見えず、帯だけが光る
    float s, ox, oy;
    HudFit((float)width, (float)height, s, ox, oy);
    LogoParams p = {};
    p.bandX = ox + shineX * s;
    p.bandY = oy + (y + h * 0.5f) * s;
    p.bandWidth = 30.0f * s;
    p.bandStrength = shine;
    p.bandSlant = 0.8f;
    p.textTop = oy + y * s;
    p.textBottom = oy + (y + h) * s;
    DrawWithLogoShader(p, [&] { HudQuad(x + w * 0.5f, y + h * 0.5f, w, h, color, 0.0f); });
}
void Graphics::DrawWithLogoShader(const LogoParams& p, const std::function<void()>& draw)
{
    context->UpdateSubresource(logoCB.Get(), 0, nullptr, &p, 0, 0);

    // いま溜めている HUD をいったん描き切り、ロゴのシェーダーで描いてから、元の描き方に戻す
    spriteBatch->End();
    spriteBatch->Begin(DirectX::SpriteSortMode_Deferred, nullptr, nullptr, nullptr, nullptr, [this]
        {
            context->PSSetShader(logoPS.Get(), nullptr, 0);
            context->PSSetConstantBuffers(5, 1, logoCB.GetAddressOf());
        }, HudTransform());
    draw();
    spriteBatch->End();
    BeginHUD();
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
    spriteBatch->Draw(vignetteTex.Get(), HudScreenRect(), color);   // 余りも含めた画面全体
}

void Graphics::HudFillScreen(DirectX::XMVECTORF32 color)
{
    spriteBatch->Draw(whiteTex.Get(), HudScreenRect(), color);
}

DirectX::XMFLOAT2 Graphics::NdcToHud(float ndcX, float ndcY) const
{
    float s, ox, oy;
    HudFit((float)width, (float)height, s, ox, oy);
    const float px = (ndcX * 0.5f + 0.5f) * (float)width;    // 画面のピクセル
    const float py = (0.5f - ndcY * 0.5f) * (float)height;
    return DirectX::XMFLOAT2((px - ox) / s, (py - oy) / s);
}
DirectX::XMFLOAT2 Graphics::HudMeasure(const std::string& text, float scale)
{
    std::wstring w = Utf8ToWide(text);
    DirectX::XMVECTOR size = spriteFont->MeasureString(w.c_str());
    return DirectX::XMFLOAT2(DirectX::XMVectorGetX(size) * scale,
        DirectX::XMVectorGetY(size) * scale);
}

void Graphics::HudGlow(float cx, float cy, float radius, DirectX::XMVECTORF32 color)
{
    // 64x64 のテクスチャの真ん中を (cx, cy) に合わせ、直径 2*radius に広げる（位置は小数のまま。動く光が1画素ずつ跳ねない）
    const float s = radius / 32.0f;
    spriteBatch->Draw(glowTex.Get(), DirectX::XMFLOAT2(cx, cy), nullptr, color,
        0.0f, DirectX::XMFLOAT2(32.0f, 32.0f), DirectX::XMFLOAT2(s, s));
}

std::vector<DirectX::XMFLOAT2> Graphics::HudTextPoints(const std::string& text, float scale, float step)
{
    std::vector<DirectX::XMFLOAT2> points;
    const DirectX::XMFLOAT2 size = HudMeasure(text, scale);
    const UINT w = (UINT)ceilf(size.x);
    const UINT h = (UINT)ceilf(size.y);
    if (w == 0 || h == 0 || step < 1.0f) return points;

    // 字を描く先（画面には出さない）と、CPU で読むための写し先
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target, staging;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> targetRTV;
    if (FAILED(device->CreateTexture2D(&td, nullptr, target.GetAddressOf()))) return points;
    if (FAILED(device->CreateRenderTargetView(target.Get(), nullptr, targetRTV.GetAddressOf()))) return points;
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&td, nullptr, staging.GetAddressOf()))) return points;

    // 白で描く。SpriteBatch は今のビューポートで座標を決めるので、描く先と同じ大きさにする
    const float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    context->OMSetRenderTargets(1, targetRTV.GetAddressOf(), nullptr);
    context->ClearRenderTargetView(targetRTV.Get(), clear);
    D3D11_VIEWPORT vp = {};
    vp.Width = (float)w; vp.Height = (float)h; vp.MaxDepth = 1.0f;
    context->RSSetViewports(1, &vp);
    const std::wstring wtext = Utf8ToWide(text);
    spriteBatch->Begin();
    spriteFont->DrawString(spriteBatch.get(), wtext.c_str(), DirectX::XMFLOAT2(0.0f, 0.0f),
        DirectX::Colors::White, 0.0f, DirectX::XMFLOAT2(0.0f, 0.0f), scale);
    spriteBatch->End();

    // いつもの描画先へ戻す
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    SetMainViewport();

    // 読み戻して、字の上（不透明さが半分より上）の点を step ごとに拾う
    context->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return points;
    const uint8_t* bytes = (const uint8_t*)mapped.pData;
    for (float y = step * 0.5f; y < (float)h; y += step)
        for (float x = step * 0.5f; x < (float)w; x += step)
            if (bytes[(UINT)y * mapped.RowPitch + (UINT)x * 4 + 3] > 128)
                points.push_back(DirectX::XMFLOAT2(x, y));
    context->Unmap(staging.Get(), 0);
    return points;
}
void Graphics::DrawTextUI(const std::string& text, int x, int y)
{
    std::wstring w = Utf8ToWide(text);
    ReportMissingGlyphs(*spriteFont, w);
    BeginHUD();
    spriteFont->DrawString(spriteBatch.get(), w.c_str(),
        DirectX::XMFLOAT2((float)x, (float)y), DirectX::Colors::White);
    spriteBatch->End();
}
void Graphics::HudCrosshair(float gap)
{
    const float cx = 640.0f, cy = 360.0f, len = 8.0f, th = 2.0f;
    HudRect(cx - gap - len, cy - th * 0.5f, len, th, DirectX::Colors::White);   // 左
    HudRect(cx + gap, cy - th * 0.5f, len, th, DirectX::Colors::White);         // 右
    HudRect(cx - th * 0.5f, cy - gap - len, th, len, DirectX::Colors::White);   // 上
    HudRect(cx - th * 0.5f, cy + gap, th, len, DirectX::Colors::White);         // 下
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

    const double before = PerfLog::NowMs();
    swapChain->Present(vsync ? 1 : 0, 0);
    presentMs = PerfLog::NowMs() - before;
}