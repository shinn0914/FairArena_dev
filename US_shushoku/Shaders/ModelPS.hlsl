#include "Common.hlsli"

// モデルごとの値（Model::Draw が毎回入れる）。輪郭の光の色で味方と敵を見分ける（step4）
cbuffer ModelParams : register(b3)
{
    float4 rimColor;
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

float4 main(PS_INPUT input) : SV_TARGET
{
    float3 N = normalize(input.normal);
    float ndl = saturate(dot(N, LIGHT_DIR));
    float shadow = ShadowFactor(input.worldPos);
    float lit = 0.55f + 0.45f * ndl * shadow;

    float3 base = input.color.rgb * 0.75f + 0.12f;
    float3 col = base * lit;

    // リムライト：輪郭を縁取って背景から浮かせる（視認性）。影の影響は受けない。
    // 色は描く側が決める（相手は味方が青・敵が赤、ほかは今までの水色）
    float3 Nv = normalize(input.vnormal);
    float3 V = normalize(-input.vpos);
    float rim = pow(1.0f - saturate(dot(Nv, V)), 3.0f);
    col += rim * rimColor.rgb * 0.8f;

    return float4(col, input.color.a);
}