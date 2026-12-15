#include "MapLight.hlsli"

// マップ（描画「速い」）。MapBakePS.hlsl で焼いておいた模様を読むだけにする
Texture2D baked : register(t1);
SamplerState bakedSampler : register(s1);

float4 main(PS_INPUT input) : SV_TARGET
{
    float4 b = baked.Sample(bakedSampler, input.atlas);
    int mat = (int) (input.info.x + 0.5f);
    float sun = b.a;
    [branch]
    if (dot(input.normal, LIGHT_DIR) > 0.0f)
        sun *= ShadowTaps(input.worldPos, 1);
    return Shade(input, mat, b.rgb / BAKE_SCALE, Ambient(input.normal), sun);
}