#include "Common.hlsli"

// b0 の world だけ使い、視点は b2 のライト行列。
// これによりオブジェクト側の Draw を書き換えずに深度を焼ける。
struct VS_INPUT
{
    float3 position : POSITION;
    float4 color : COLOR;
};

float4 main(VS_INPUT input) : SV_POSITION
{
    float4 p = float4(input.position, 1.0f);
    p = mul(p, world);
    p = mul(p, lightView);
    p = mul(p, lightProj);
    return p;
}