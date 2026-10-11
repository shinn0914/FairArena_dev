#include "Common.hlsli"

struct VS_INPUT
{
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
};

struct VS_OUTPUT
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
};

VS_OUTPUT main(VS_INPUT input)
{
    VS_OUTPUT o;
    float4 wp = mul(float4(input.position, 1.0f), world);
    float4 vp = mul(wp, view);
    o.position = mul(vp, projection);
    o.uv = input.uv;
    o.color = input.color;
    return o;
}