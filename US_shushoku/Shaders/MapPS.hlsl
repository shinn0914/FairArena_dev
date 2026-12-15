#include "MapLight.hlsli"
#include "MapPattern.hlsli"

// マップ（描画「きれい」）。模様を毎フレーム計算するので、どれだけ近づいてもぼやけない
float4 main(PS_INPUT input) : SV_TARGET
{
    float2 uv = input.face.xy;
    int mat = (int) (input.info.x + 0.5f);
    float2 w = fwidth(uv);
    float px = clamp(max(w.x, w.y), 0.002f, 1.0f);
    Surface s = Pattern(mat, input.worldPos, uv, input.face.zw, input.normal, input.info.y, px);

    // 影を調べるのは重いので、光の裏側の面では調べない
    float3 N = WorldNormal(input.normal, s.tilt);
    float sun = saturate(dot(N, LIGHT_DIR));
    [branch]
    if (sun > 0.0f)
        sun *= ShadowFactor(input.worldPos);
    return Shade(input, mat, s.color, Ambient(N), sun);
}