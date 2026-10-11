#pragma once
// Hit volumes and the ray test shared by the server's authoritative hit test
// and the client's hit prediction. The two must agree exactly, so the numbers
// and the arithmetic live only here. Keep this file byte-identical in
// US_shushoku/ and GameServer/, like the SharedSim headers.
// ASCII only: the two trees are saved in different encodings.

namespace Hitbox
{
    // Body: a box standing on the feet position. Cut at the shoulders so the
    // air beside the head does not count as a body hit.
    constexpr float BODY_HALF = 0.40f;    // half width and half depth
    constexpr float BODY_TOP = 1.55f;     // height above the feet

    // Head: sits directly on the body (Swat.gltf: neck at 1.547, crown at 1.854).
    constexpr float HEAD_HALF = 0.22f;
    constexpr float HEAD_BOTTOM = 1.55f;
    constexpr float HEAD_TOP = 1.85f;

    // Cover is checked along the shot as far as this height on the target.
    constexpr float COVER_AIM_HEIGHT = 0.90f;

    // A shot reaches no further than this.
    constexpr float SHOT_MAX_DIST = 100.0f;

    struct Box { float minX, minY, minZ, maxX, maxY, maxZ; };

    // Boxes for a player whose feet are at (x, y, z). shrink pulls every face
    // in by that much: the server passes 0, the client's prediction a margin.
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

    // Ray from (ox, oy, oz) along (dx, dy, dz) against a box, no further than
    // maxDist. Slab method, one axis at a time.
    inline bool RayHitsBox(float ox, float oy, float oz,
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
                // Parallel to this pair of faces: inside the slab or never.
                if (o[a] < lo[a] || o[a] > hi[a]) return false;
                continue;
            }
            float t1 = (lo[a] - o[a]) / d[a];
            float t2 = (hi[a] - o[a]) / d[a];
            if (t1 > t2) { float t = t1; t1 = t2; t2 = t; }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
        return true;
    }
}