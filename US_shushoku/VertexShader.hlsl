// ========================================
// ConstantBuffer
// CPUから送られる行列
// ========================================

cbuffer ConstantBuffer : register(b0)
{
    matrix world;
    matrix view;
    matrix projection;
};

struct VS_INPUT
{
    float3 position : POSITION;
    float4 color : COLOR;
};

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT output;

    // float4へ変換
    float4 pos = float4(input.position, 1.0f);

    // ワールド変換
    pos = mul(pos, world);

    // ビュー変換
    pos = mul(pos, view);

    // 射影変換
    pos = mul(pos, projection);

    output.position = pos;

    output.color = input.color;

    return output;
}