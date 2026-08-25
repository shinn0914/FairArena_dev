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

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float3 vnormal : TEXCOORD0;
    float3 vpos : TEXCOORD1;
    float3 worldPos : TEXCOORD2;
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT o;
    float4 p = float4(input.position, 1.0f);
    float3 n = input.normal;

    // 重み合計 0 の頂点は静的メッシュ（銃など）としてスキニングを飛ばす
    float wsum = input.weights.x + input.weights.y + input.weights.z + input.weights.w;
    if (wsum > 0.0001f)
    {
        float4 sp = 0;
        float3 sn = 0;
        [unroll]
        for (int i = 0; i < 4; ++i)
        {
            float w = input.weights[i];
            if (w > 0.0f)
            {
                matrix b = bones[input.boneIds[i]];
                sp += w * mul(p, b);
                sn += w * mul(n, (float3x3) b);
            }
        }
        p = float4(sp.xyz, 1.0f);
        n = sn;
    }

    float4 wp = mul(p, world);
    float4 vp = mul(wp, view);
    o.position = mul(vp, projection);
    float3 wn = normalize(mul(n, (float3x3) world));
    o.normal = wn;
    o.vnormal = normalize(mul(wn, (float3x3) view));
    o.vpos = vp.xyz;
    o.worldPos = wp.xyz;
    o.color = input.color;
    return o;
}