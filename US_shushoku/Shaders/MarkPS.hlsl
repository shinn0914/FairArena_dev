struct PS_INPUT
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR; // r = 当たったばかりの熱さ、g = 形を変える種、a = 濃さ
};

// 弾痕。真ん中の黒い穴、欠けた縁、まわりの煤を、テクスチャを使わずに描く
float4 main(PS_INPUT input) : SV_TARGET
{
    float2 d = input.uv * 2.0f - 1.0f;
    float r = length(d);
    float angle = atan2(d.y, d.x);
    float seed = input.color.g * 6.2831853f;

    // 縁のぎざぎざ。種を変えると、1つずつ違う形になる
    float chip = 1.0f + 0.10f * sin(angle * 2.0f + seed) + 0.07f * sin(angle * 3.0f - seed * 2.0f)
        + 0.05f * sin(angle * 7.0f + seed * 5.0f);

    float hole = 1.0f - smoothstep(0.22f * chip, 0.30f * chip, r);
    float rim = 1.0f - smoothstep(0.34f * chip, 0.44f * chip, r);
    float soot = saturate(1.0f - r);
    soot = soot * soot * 0.6f;

    float3 rgb = lerp(float3(0.05f, 0.045f, 0.04f), float3(0.66f, 0.63f, 0.58f), rim);
    rgb = lerp(rgb, float3(0.02f, 0.02f, 0.02f), hole);
    float a = max(soot, max(rim * 0.45f, hole));

    // 当たったばかりの間は赤く光る。どれが新しい弾か分かるように
    float glow = input.color.r * (1.0f - smoothstep(0.0f, 0.75f, r));
    rgb += float3(1.0f, 0.5f, 0.15f) * glow;
    a = max(a, glow);

    return float4(rgb, a * input.color.a);
}