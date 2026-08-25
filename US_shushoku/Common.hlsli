// 全シェーダ共通の定数バッファとライト定義。各 .hlsl から #include する。
cbuffer ConstantBuffer : register(b0)
{
    matrix world;
    matrix view;
    matrix projection;
};

cbuffer LightBuffer : register(b2)
{
    matrix lightView;
    matrix lightProj;
};

// 影を落とす方向光。Graphics::BeginShadowPass のライト行列と向きを合わせること。
static const float3 LIGHT_DIR = normalize(float3(0.4f, 0.9f, 0.3f));
// --- シャドウマップ ---
Texture2D shadowMap : register(t0);
SamplerComparisonState shadowSampler : register(s0);

static const float SHADOW_TEXEL = 1.0f / 2048.0f; // SHADOW_SIZE と合わせる
static const float SHADOW_BIAS = 0.0015f; // シャドウアクネ対策

// ワールド座標がライトから見て影の中かを返す（1=明るい, 0=影）。3x3 PCF で境界をぼかす。
float ShadowFactor(float3 worldPos)
{
    float4 lp = mul(float4(worldPos, 1.0f), lightView);
    lp = mul(lp, lightProj);
    lp.xyz /= lp.w;

    // ライト空間 [-1,1] → テクスチャ座標 [0,1]（Y は上下反転）
    float2 uv = lp.xy * float2(0.5f, -0.5f) + 0.5f;
    if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
        return 1.0f;

    float d = lp.z - SHADOW_BIAS;
    float s = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
            s += shadowMap.SampleCmpLevelZero(shadowSampler, uv + float2(x, y) * SHADOW_TEXEL, d);
    return s / 9.0f;
}