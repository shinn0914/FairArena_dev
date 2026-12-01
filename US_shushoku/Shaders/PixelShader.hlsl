#include "Common.hlsli"

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float4 color : COLOR;
    float3 worldPos : TEXCOORD0;
};

float4 main(PS_INPUT input) : SV_TARGET
{
    // 頂点に法線を持たせず、ワールド座標の画面微分から面法線を作る（フラットシェーディング）
    float3 N = normalize(cross(ddx(input.worldPos), ddy(input.worldPos)));
    float ndl = saturate(abs(dot(N, LIGHT_DIR)));
    float shadow = ShadowFactor(input.worldPos);
    float lit = 0.45f + 0.55f * ndl * shadow; // 環境光は残すので影も真っ黒にはならない（影が見えるよう少し下げた）
    return float4(input.color.rgb * lit, input.color.a);
}