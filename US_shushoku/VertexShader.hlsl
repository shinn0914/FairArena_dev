#include "Common.hlsli"

struct VS_INPUT
{
    float3 position : POSITION;
    float4 color : COLOR;
};
struct PS_INPUT
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
    float3 worldPos : TEXCOORD0;
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT output;
    float4 pos = float4(input.position, 1.0f);
    pos = mul(pos, world);
    output.worldPos = pos.xyz; // ピクセルシェーダで面法線を作るため
    pos = mul(pos, view);
    pos = mul(pos, projection);
    output.position = pos;
    output.color = input.color;
    return output;
}