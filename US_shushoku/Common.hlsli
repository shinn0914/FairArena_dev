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