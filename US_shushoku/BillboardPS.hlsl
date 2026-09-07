struct PS_INPUT
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
};

// テクスチャを使わず、中心から外へ二乗で減衰させて丸い発光にする
float4 main(PS_INPUT input) : SV_TARGET
{
    float2 d = input.uv * 2.0f - 1.0f;
    float r = saturate(1.0f - dot(d, d));
    float a = r * r;
    return float4(input.color.rgb * a * input.color.a, 1.0f);
}