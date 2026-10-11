#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

/// @brief .hlsl を実行時コンパイルしてシェーダを生成する共通ヘルパ。
///        失敗時はコンパイルエラーを Debug::Log に出力する。
namespace ShaderUtil
{
    /// @param blobOut InputLayout 作成に使う場合に受け取る（不要なら nullptr）
    bool CreateVS(ID3D11Device* device, const wchar_t* file,
        ID3D11VertexShader** outVS, ID3DBlob** blobOut = nullptr);
    bool CreatePS(ID3D11Device* device, const wchar_t* file,
        ID3D11PixelShader** outPS);
}