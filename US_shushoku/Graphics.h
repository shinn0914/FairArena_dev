#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include<DirectXMath.h>
#include<wrl/client.h>
#include<vector>
#include<string>
#include"Collision.h"

#include"Camera.h"
#include"World.h"
#include"Weapon.h"
#include"Player.h"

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

    void DrawCrosshair();

    void DrawTextUI(const std::string& text, int x, int y);

    ID3D11Device* GetDevice() const;
    ID3D11DeviceContext* GetContext() const;
    ID3D11VertexShader* GetVertexShader() const;

    ID3D11PixelShader* GetPixelShader() const;

    ID3D11InputLayout* GetInputLayout() const;

    ID3D11Buffer*GetConstantBuffer() const;

    ID3D11BlendState* GetBlendState() const;

    float GetAspectRatio() const;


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

    //射撃
    Weapon weapon;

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

};

