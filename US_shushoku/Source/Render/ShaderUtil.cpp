#include "Render/ShaderUtil.h"
#include "App/Debug.h"
#include <string>

namespace {
    /// @brief 指定ファイルを target プロファイルでコンパイルする（エントリは main 固定）。
    ///        シェーダーは Shaders フォルダーにまとめてある。Visual Studio から起動したときは
    ///        プロジェクトのフォルダー、bat から起動したときは出力先（ビルド後にコピー）から読む
    bool Compile(const wchar_t* file, const char* target, ID3DBlob** blob)
    {
        std::wstring path = std::wstring(L"Shaders/") + file;
        Microsoft::WRL::ComPtr<ID3DBlob> err;
        HRESULT hr = D3DCompileFromFile(
            path.c_str(), nullptr,
            D3D_COMPILE_STANDARD_FILE_INCLUDE,   // #include "Common.hlsli" を解決する
            "main", target, 0, 0, blob, err.GetAddressOf());
        if (FAILED(hr))
        {
            char name[256] = {}; size_t n = 0;
            wcstombs_s(&n, name, file, sizeof(name) - 1);
            Debug::Log(std::string("[Shader] ") + name + " : " +
                (err ? (const char*)err->GetBufferPointer() : "file not found"));
            return false;
        }
        return true;
    }
}

bool ShaderUtil::CreateVS(ID3D11Device* device, const wchar_t* file,
    ID3D11VertexShader** outVS, ID3DBlob** blobOut)
{
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (!Compile(file, "vs_5_0", blob.GetAddressOf())) return false;
    if (FAILED(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(),
        nullptr, outVS))) return false;
    if (blobOut) *blobOut = blob.Detach();
    return true;
}

bool ShaderUtil::CreatePS(ID3D11Device* device, const wchar_t* file, ID3D11PixelShader** outPS)
{
    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (!Compile(file, "ps_5_0", blob.GetAddressOf())) return false;
    return SUCCEEDED(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(),
        nullptr, outPS));
}