// タイトルのロゴの文字（Graphics::HudLogoText）のピクセルシェーダー。SpriteBatch のふつうの文字（字の形 × 色）に、2つ足す。
// ・字の上の端から下の端へ、白から青みがかった銀へ色を変える（金属の板のように）
// ・斜めの光の帯を、字の形の上にだけ重ねる。帯は画面の位置で決めるので、字をまたいでつながって見える
Texture2D<float4> Texture : register(t0);
sampler TextureSampler : register(s0);

cbuffer LogoBuffer : register(b5)
{
    float2 bandCenter; // 帯の真ん中の線が通る点（画面のピクセル）
    float bandWidth; // 帯の幅（ピクセル）
    float bandStrength; // 帯の明るさ（0 で光らない）
    float bandSlant; // 帯の傾き（下へ1ピクセル進むごとに、左へずれる量）
    float textTop; // 字の上の端と下の端（画面のピクセル）
    float textBottom;
    float pad;
};

// 引数の並びは SpriteBatch の頂点シェーダーが出す順（色・テクスチャの位置・画面の位置）
float4 main(float4 color : COLOR0, float2 texCoord : TEXCOORD0, float4 position : SV_Position) : SV_Target0
{
    float4 base = Texture.Sample(TextureSampler, texCoord) * color; // ふつうの文字（乗算済みアルファ）

    // 上から下へ：白 → 青みがかった銀
    float t = saturate((position.y - textTop) / (textBottom - textTop));
    float3 tint = lerp(float3(1.0f, 1.0f, 1.0f), float3(0.55f, 0.66f, 0.86f), t);

    // 光の帯：ぼんやりした広い光と、細く明るい芯
    float d = (position.x - bandCenter.x) + (position.y - bandCenter.y) * bandSlant;
    float w2 = bandWidth * bandWidth;
    float band = exp(-d * d / w2) * 0.35f + exp(-d * d / (w2 * 0.03f));
    float3 shine = float3(1.0f, 0.92f, 0.7f) * band * bandStrength;

    return float4(base.rgb * tint + shine * base.a, base.a);
}