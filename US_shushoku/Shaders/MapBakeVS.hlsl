#include "MapLight.hlsli"

// 模様を画像に焼くときの頂点。画面の位置ではなく、画像の中の位置（atlas）へ置く
struct VS_INPUT
{
    float3 position : POSITION;
    float4 face : COLOR;
    float3 normal : NORMAL;
    float2 info : TEXCOORD0;
    float2 atlas : TEXCOORD1;
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT o;
    o.position = float4(input.atlas.x * 2.0f - 1.0f, 1.0f - input.atlas.y * 2.0f, 0.5f, 1.0f);
    o.worldPos = input.position;
    o.face = input.face;
    o.normal = input.normal;
    o.info = input.info;
    o.atlas = input.atlas;
    return o;
}