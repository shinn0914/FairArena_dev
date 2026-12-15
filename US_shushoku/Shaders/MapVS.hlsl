#include "MapLight.hlsli"

// マップ（床・壁・遮蔽物・外の建物）。頂点は最初からワールドの位置で入っている（MapMesh.cpp の MapVertex と同じ並び）
struct VS_INPUT
{
    float3 position : POSITION;
    float4 face : COLOR; // 面の上での位置（m）と、面の大きさ（m）
    float3 normal : NORMAL;
    float2 info : TEXCOORD0; // x = 材質の番号、y = 色むらの種
    float2 atlas : TEXCOORD1; // 焼いた画像の中の位置
};

PS_INPUT main(VS_INPUT input)
{
    PS_INPUT o;
    o.worldPos = input.position;
    o.position = mul(mul(float4(input.position, 1.0f), view), projection);
    o.face = input.face;
    o.normal = input.normal;
    o.info = input.info;
    o.atlas = input.atlas;
    return o;
}