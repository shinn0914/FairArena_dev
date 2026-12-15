// マップの光と陰。模様を計算する MapPS.hlsl と、焼いた画像を読む MapFastPS.hlsl の両方から使う
#include "Common.hlsli"

// 遮蔽物の底面。床と接する所を暗くするのに使う
cbuffer MapBoxes : register(b4)
{
    float4 boxRect[16]; // xy = 中心の x, z、zw = 半分の大きさ
    float4 boxCount; // x = 使っている数
};

struct PS_INPUT
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float4 face : TEXCOORD1;
    nointerpolation float3 normal : NORMAL;
    nointerpolation float2 info : TEXCOORD2;
    float2 atlas : TEXCOORD3; // 焼いた画像の中の位置
};

// 材質の番号。MapMesh.cpp の Material と同じ
static const int FLOOR = 0;
static const int PLASTER = 1;
static const int STONE = 2;
static const int CRATE = 3;
static const int STEP = 4;
static const int METAL = 5;
static const int BUILDING = 6;

static const float BAKE_SCALE = 0.8f; // 焼くときの色の縮め方（1 を少し超える色が切れないように）
static const float FLOOR_Y = -1.0f;
static const float ARENA = 19.0f; // 外周の壁の内側

// 面の上の傾きを、ワールドの向きに直す（面の横と縦は、いつもワールドの軸に沿っている）
float3 WorldNormal(float3 n, float2 tilt)
{
    float3 t = (abs(n.x) > 0.5f) ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 b = (abs(n.y) > 0.5f) ? float3(0, 0, 1) : float3(0, 1, 0);
    return normalize(n + t * tilt.x + b * tilt.y);
}

// 日陰の明るさ。空の青みを受ける。日陰の面どうしも向きで差を付ける
float3 Ambient(float3 N)
{
    float3 ambient = lerp(float3(0.46f, 0.41f, 0.36f), float3(0.56f, 0.59f, 0.64f), N.y * 0.5f + 0.5f);
    return ambient + 0.10f * saturate(dot(N, normalize(float3(-0.8f, 0.2f, -0.45f))));
}

// 接する所の暗がり。縦の面は足元、床は遮蔽物と外周の壁の近く
float ContactShade(PS_INPUT input, int mat)
{
    float3 wp = input.worldPos;
    float3 n = input.normal;
    float2 uv = input.face.xy;
    float2 size = input.face.zw;
    float ao = 1.0f;
    if (mat == FLOOR)
    {
        ao = lerp(0.62f, 1.0f, sqrt(saturate((ARENA - max(abs(wp.x), abs(wp.z))) / 1.1f)));
        int count = (int) boxCount.x;
        float near2 = 1.0f; // いちばん近い遮蔽物までの距離の2乗
        for (int i = 0; i < count; ++i)
        {
            float2 d = max(abs(wp.xz - boxRect[i].xy) - boxRect[i].zw, 0.0f);
            near2 = min(near2, dot(d, d));
        }
        ao = min(ao, lerp(0.55f, 1.0f, sqrt(saturate(sqrt(near2) / 0.8f))));
    }
    else if (abs(n.y) < 0.5f && mat != BUILDING)
    {
        ao = lerp(0.60f, 1.0f, sqrt(saturate((wp.y - FLOOR_Y) / 0.9f)));
        if (size.x > 30.0f)
            ao *= lerp(0.70f, 1.0f, sqrt(saturate(min(uv.x, size.x - uv.x) / 1.2f))); // 部屋の隅
    }
    return ao;
}

// 色に光を当てて仕上げる。sun は日なたの強さ（影も入れた後）
float4 Shade(PS_INPUT input, int mat, float3 color, float3 ambient, float sun)
{
    float3 col = color * (ambient * ContactShade(input, mat) + float3(0.66f, 0.59f, 0.47f) * sun);

    // 遠くは空の色にかすませる。会場の中では、ほとんど効かない
    float3 eye = -mul((float3x3) view, view._m30_m31_m32);
    float haze = saturate((distance(input.worldPos, eye) - 25.0f) / 60.0f);
    col = lerp(col, float3(0.80f, 0.84f, 0.88f), haze * 0.75f);
    return float4(saturate(col), 1.0f);
}