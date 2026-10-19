#pragma once
// 当たりの箱とレイの判定。サーバーの権威を持つ当たり判定と、クライアントの
// 命中予測の両方で使う。2つはぴったり一致しなければならないので、数値と計算は
// ここにだけ置く（クライアントとサーバーは、Shared/Sim のこの1つのファイルを読む）。

namespace Hitbox
{
    // 胴：足元に立つ箱。肩の高さで切ってあるので、頭の横の空間に当たっても
    // 胴に当たったことにはならない。
    constexpr float BODY_HALF = 0.40f;    // 幅と奥行きの半分
    constexpr float BODY_TOP = 1.55f;     // 足元からの高さ

    // 頭：胴の真上に乗る（Swat.gltf では首が 1.547、頭のてっぺんが 1.854）。
    constexpr float HEAD_HALF = 0.22f;
    constexpr float HEAD_BOTTOM = 1.55f;
    constexpr float HEAD_TOP = 1.85f;

    // 遮蔽は、射撃の線に沿って、相手のこの高さまでを調べる。
    constexpr float COVER_AIM_HEIGHT = 0.90f;

    // 弾はこれより遠くへは届かない。
    constexpr float SHOT_MAX_DIST = 100.0f;

    struct Box { float minX, minY, minZ, maxX, maxY, maxZ; };

    // 足元が (x, y, z) にいるプレイヤーの箱。shrink の分だけ、どの面も内側へ寄せる。
    // サーバーは 0 を、クライアントの予測は余白を渡す。
    inline Box BodyBox(float x, float y, float z, float shrink = 0.0f)
    {
        return { x - BODY_HALF + shrink, y + shrink,            z - BODY_HALF + shrink,
                 x + BODY_HALF - shrink, y + BODY_TOP - shrink, z + BODY_HALF - shrink };
    }
    inline Box HeadBox(float x, float y, float z, float shrink = 0.0f)
    {
        return { x - HEAD_HALF + shrink, y + HEAD_BOTTOM + shrink, z - HEAD_HALF + shrink,
                 x + HEAD_HALF - shrink, y + HEAD_TOP - shrink,    z + HEAD_HALF - shrink };
    }

    // (ox, oy, oz) から (dx, dy, dz) の向きへ、maxDist までのレイと箱の判定。
    // スラブ法で、1軸ずつ調べる。当たれば箱に入った所までの距離（0 以上）、
    // 当たらなければ -1 を返す。距離は、1発の弾が誰に当たるか（いちばん手前）を決めるのに使う
    inline float RayHitDist(float ox, float oy, float oz,
        float dx, float dy, float dz,
        float maxDist, const Box& b)
    {
        const float o[3] = { ox, oy, oz };
        const float d[3] = { dx, dy, dz };
        const float lo[3] = { b.minX, b.minY, b.minZ };
        const float hi[3] = { b.maxX, b.maxY, b.maxZ };
        float tmin = 0.0f;
        float tmax = maxDist;
        for (int a = 0; a < 3; ++a)
        {
            if (d[a] > -1e-6f && d[a] < 1e-6f)
            {
                // この面の組と平行：板の内側にいるか、決して当たらないかのどちらか。
                if (o[a] < lo[a] || o[a] > hi[a]) return -1.0f;
                continue;
            }
            float t1 = (lo[a] - o[a]) / d[a];
            float t2 = (hi[a] - o[a]) / d[a];
            if (t1 > t2) { float t = t1; t1 = t2; t2 = t; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return -1.0f;
        }
        return tmin;
    }

    // RayHitDist と同じ判定で、当たったかどうかだけを返す
    inline bool RayHitsBox(float ox, float oy, float oz,
        float dx, float dy, float dz,
        float maxDist, const Box& b)
    {
        return RayHitDist(ox, oy, oz, dx, dy, dz, maxDist, b) >= 0.0f;
    }
}