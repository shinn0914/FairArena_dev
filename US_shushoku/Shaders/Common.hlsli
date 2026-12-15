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
static const float3 LIGHT_DIR = normalize(float3(0.55f, 0.7f, 0.4f)); // 高さ約45°（影が物の高さと同じくらいまで伸びる）
// --- シャドウマップ ---
Texture2D shadowMap : register(t0);
SamplerComparisonState shadowSampler : register(s0);

static const float SHADOW_TEXEL = 1.0f / 2048.0f; // SHADOW_SIZE と合わせる
static const float SHADOW_BIAS = 0.0015f; // シャドウアクネ対策
static const float SHADOW_SOFT_STEP = 1.5f; // PCF で拾う間隔（テクセル）。広げるほど影のふちがぼける

// ワールド座標がライトから見て影の中かを返す（1=明るい, 0=影）。まわり r 点ずつの PCF で境界をぼかす（ソフトシャドウ）。
float ShadowTaps(float3 worldPos, const int r)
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
    for (int y = -r; y <= r; ++y)
        [unroll]
        for (int x = -r; x <= r; ++x)
            s += shadowMap.SampleCmpLevelZero(shadowSampler, uv + float2(x, y) * SHADOW_TEXEL * SHADOW_SOFT_STEP, d);
    return s / ((2 * r + 1) * (2 * r + 1));
}

// ふつうの影。5x5 でぼかす
float ShadowFactor(float3 worldPos)
{
    return ShadowTaps(worldPos, 2);
}