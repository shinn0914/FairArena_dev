#include "Common.hlsli"

// スカイドームの頂点。球（半径1）の上の位置を、そのまま「カメラから見た向き」として PS へ渡す
struct VS_INPUT
{
    float3 position : POSITION;
};

struct VS_OUTPUT
{
    float4 position : SV_POSITION;
    float3 dir : TEXCOORD0; // 球の中心（カメラ）から見た向き
};

VS_OUTPUT main(VS_INPUT input)
{
    VS_OUTPUT o;
    float4 wp = mul(float4(input.position, 1.0f), world);
    float4 vp = mul(wp, view);
    o.position = mul(vp, projection).xyww; // 深度をいちばん奥にする。会場に隠れる所は計算しないで済む
    o.dir = input.position;
    return o;
}