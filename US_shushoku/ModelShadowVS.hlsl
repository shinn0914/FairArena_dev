#include "Common.hlsli"

cbuffer BoneBuffer : register(b1)
{
    matrix bones[128];
};

struct VS_INPUT
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    uint4 boneIds : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};

float4 main(VS_INPUT input) : SV_POSITION
{
    float4 p = float4(input.position, 1.0f);
    float wsum = input.weights.x + input.weights.y + input.weights.z + input.weights.w;
    if (wsum > 0.0001f)
    {
        float4 sp = 0;
        [unroll]
        for (int i = 0; i < 4; ++i)
            if (input.weights[i] > 0.0f)
                sp += input.weights[i] * mul(p, bones[input.boneIds[i]]);
        p = float4(sp.xyz, 1.0f);
    }
    p = mul(p, world);
    p = mul(p, lightView);
    p = mul(p, lightProj);
    return p;
}