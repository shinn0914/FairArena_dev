#include "MapLight.hlsli"
#include "MapPattern.hlsli"

// 模様を画像に焼く（描画「速い」の準備）。rgb = 色、a = 光の当たり方。
// 影と暗がりと遠くのかすみは、描くときに足すので入れない
float4 main(PS_INPUT input) : SV_TARGET
{
    float2 uv = input.face.xy;
    float2 size = input.face.zw;
    float px = max(fwidth(uv.x), fwidth(uv.y));
    uv = clamp(uv, 0.0005f, size - 0.0005f); // 面のまわりの余白は、縁の色で埋める
    int mat = (int) (input.info.x + 0.5f);
    Surface s = Pattern(mat, input.worldPos, uv, size, input.normal, input.info.y, px);

    // 描くときは面の向きのままの明るさ（Ambient）を掛けるので、傾きによる違いをここで入れておく
    float3 N = WorldNormal(input.normal, s.tilt);
    float3 ratio = Ambient(N) / Ambient(input.normal);
    return float4(saturate(s.color * ratio * BAKE_SCALE), saturate(dot(N, LIGHT_DIR)) / ratio.g);
}