#include "Common.hlsli"

// スカイドームの色。上ほど濃い青で地平線は白っぽく、太陽は影を落とす光と同じ向き（LIGHT_DIR）に置く。
// 雲は値ノイズを重ねた形で、空を平らな天井に見立てて貼る（地平線に近いほど遠く小さく見える）。
// 地平線より下は、遠くの地面の色にする
struct PS_INPUT
{
    float4 position : SV_POSITION;
    float3 dir : TEXCOORD0;
};

// 0〜1 の乱数（格子の点ごとに決まる）
float Hash(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

// 値ノイズ（格子の点の乱数を、なめらかにつなぐ）
float Noise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(Hash(i), Hash(i + float2(1.0f, 0.0f)), u.x),
                lerp(Hash(i + float2(0.0f, 1.0f)), Hash(i + float2(1.0f, 1.0f)), u.x), u.y);
}

// 細かさの違うノイズを5枚重ねる（雲のもくもく）
float Fbm(float2 p)
{
    float v = 0.0f;
    float a = 0.5f;
    [unroll]
    for (int k = 0; k < 5; ++k)
    {
        v += a * Noise(p);
        p *= 2.03f;
        a *= 0.5f;
    }
    return v;
}

float4 main(PS_INPUT input) : SV_TARGET
{
    float3 d = normalize(input.dir);
    float up = saturate(d.y);

    // 空のグラデーション（地平線 → 真上）
    float3 horizon = float3(0.78f, 0.86f, 0.95f);
    float3 zenith = float3(0.18f, 0.40f, 0.78f);
    float3 col = lerp(horizon, zenith, pow(up, 0.5f));

    // 雲。向きを天井の位置に直してからノイズを引く。地平線の近くは薄くして消す
    if (d.y > 0.0f)
    {
        float2 uv = d.xz / (d.y + 0.15f) * 1.6f;
        float c = smoothstep(0.5f, 0.8f, Fbm(uv)) * smoothstep(0.02f, 0.25f, d.y);
        float3 cloud = lerp(float3(0.82f, 0.85f, 0.9f), float3(1.0f, 1.0f, 1.0f), saturate(dot(d, LIGHT_DIR)));
        col = lerp(col, cloud, c * 0.85f);
    }

    // 太陽（光の向き）と、そのまわりのにじみ
    float s = saturate(dot(d, LIGHT_DIR));
    col += float3(1.0f, 0.9f, 0.7f) * (pow(s, 600.0f) * 4.0f + pow(s, 12.0f) * 0.25f);

    // 地平線より下は、遠くの地面
    float3 ground = float3(0.32f, 0.33f, 0.36f);
    col = lerp(col, ground, smoothstep(0.0f, 0.08f, -d.y));
    return float4(saturate(col), 1.0f);
}