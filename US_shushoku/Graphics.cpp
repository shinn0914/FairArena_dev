#include "Graphics.h"
#include"Collision.h"
#include"Debug.h"
#include"Input.h"
#include"Enemy.h"
#include"Player.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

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

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;

    D3DCompileFromFile(
        L"VertexShader.hlsl",
        nullptr,
        nullptr,
        "main",
        "vs_5_0",
        0,
        0,
        &vsBlob,
        nullptr);

    D3DCompileFromFile(
        L"PixelShader.hlsl",
        nullptr,
        nullptr,
        "main",
        "ps_5_0",
        0,
        0,
        &psBlob,
        nullptr);

    // ========================================
    // 頂点シェーダ作成
    // ========================================

    device->CreateVertexShader(
        vsBlob->GetBufferPointer(),
        vsBlob->GetBufferSize(),
        nullptr,
        vertexShader.GetAddressOf());

    // ========================================
    // ピクセルシェーダ作成
    // ========================================

    device->CreatePixelShader(
        psBlob->GetBufferPointer(),
        psBlob->GetBufferSize(),
        nullptr,
        pixelShader.GetAddressOf());

    // ========================================
    // InputLayout定義
    // CPU側頂点構造体とShader入力を対応付け
    // ========================================

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        {
            "POSITION",
            0,
            DXGI_FORMAT_R32G32B32_FLOAT,
            0,
            0,
            D3D11_INPUT_PER_VERTEX_DATA,
            0
        },

        {
            "COLOR",
            0,
            DXGI_FORMAT_R32G32B32A32_FLOAT,
            0,
            12,
            D3D11_INPUT_PER_VERTEX_DATA,
            0
        }
    };

    device->CreateInputLayout(
        layout,
        2,
        vsBlob->GetBufferPointer(),
        vsBlob->GetBufferSize(),
        inputLayout.GetAddressOf());

    vsBlob->Release();
    psBlob->Release();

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
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange; ///< FPS側のカーソル制御を尊重
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(device.Get(), context.Get());

    // --- 2D HUD (DirectXTK SpriteBatch/SpriteFont) ---
    spriteBatch = std::make_unique<DirectX::SpriteBatch>(context.Get());
    spriteFont = std::make_unique<DirectX::SpriteFont>(device.Get(), L"hud.spritefont");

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

    return true;
}

void Graphics::BeginFrame()
{
    // ImGui: 新規フレーム開始（以降 ImGui:: 呼び出しが可能になる）
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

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
    return vertexShader.Get();
}

ID3D11PixelShader* Graphics::GetPixelShader() const
{
    return pixelShader.Get();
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
void Graphics::HudText(const std::string& text, float x, float y,
    DirectX::XMVECTORF32 color, float scale)
{
    std::wstring w(text.begin(), text.end());   // ASCII前提の簡易ワイド化
    spriteFont->DrawString(spriteBatch.get(), w.c_str(),
        DirectX::XMFLOAT2(x, y), color, 0.0f,
        DirectX::XMFLOAT2(0, 0), scale);
}
void Graphics::HudRect(float x, float y, float w, float h, DirectX::XMVECTORF32 color)
{
    RECT r = { (LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h) };
    spriteBatch->Draw(whiteTex.Get(), r, color);
}
DirectX::XMFLOAT2 Graphics::HudMeasure(const std::string& text, float scale)
{
    std::wstring w(text.begin(), text.end());
    DirectX::XMVECTOR size = spriteFont->MeasureString(w.c_str());
    return DirectX::XMFLOAT2(DirectX::XMVectorGetX(size) * scale,
        DirectX::XMVectorGetY(size) * scale);
}
void Graphics::DrawTextUI(const std::string& text, int x, int y)
{
    std::wstring w(text.begin(), text.end());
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

void Graphics::EndFrame()
{
    

    // ImGui: 描画（RTV をバインドしてからドローデータを発行）
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    // ========================================
    // バックバッファ表示
    // ========================================

    swapChain->Present(1, 0);
}