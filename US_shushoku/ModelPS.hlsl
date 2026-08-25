#include "Common.hlsli"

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

    // ƒŠƒ€ƒ‰ƒCƒgF—ÖŠs‚ğ‰æ‚Á‚Ä”wŒi‚©‚ç•‚‚©‚¹‚éi“G‚Ì‹”F«jB‰e‚Ì‰e‹¿‚Íó‚¯‚È‚¢
    float3 Nv = normalize(input.vnormal);
    float3 V = normalize(-input.vpos);
    float rim = pow(1.0f - saturate(dot(Nv, V)), 3.0f);
    col += rim * float3(0.5f, 0.7f, 1.0f) * 0.8f;

    return float4(col, input.color.a);
}