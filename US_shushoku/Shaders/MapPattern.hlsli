// マップの模様。面の上の位置（m）から計算する（使う画像は、起動時に計算で作る乱数の表だけ）。
// 形は箱のままで、角の丸みや目地の凹みは光の当て方だけで見せる（見える形と当たりの箱がずれない）

// 乱数の表（256x256）。ノイズを引くたびに乱数を4つ計算しなくて済む。MapMesh.cpp で作る
Texture2D noiseMap : register(t1);
SamplerState noiseSampler : register(s1);

float Hash(float2 p)
{
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
}

float Noise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0f - 2.0f * f);
    return noiseMap.SampleLevel(noiseSampler, (i + f + 0.5f) / 256.0f, 0.0f).r;
}

// 細かさの違うノイズを3枚重ねる（0〜1、真ん中は 0.5）
float Fbm(float2 p)
{
    return (Noise(p) * 0.5f + Noise(p * 2.1f + 17.3f) * 0.3f + Noise(p * 4.3f + 5.1f) * 0.2f);
}

// 真ん中からの距離 d が w より近い所を 1 にする線。遠くて1点より細くなる線は、ちらつかないよう薄くする
float Band(float d, float w, float px)
{
    return (1.0f - smoothstep(w, w + px, d)) * saturate(w * 2.0f / px);
}

// 四角（中心 c、半分の大きさ h）の中なら 1
float Rect(float2 p, float2 c, float2 h, float px)
{
    float2 d = abs(p - c) - h;
    return 1.0f - smoothstep(0.0f, px, max(d.x, d.y));
}

// 1枚の板や石の縁の傾き。左の縁は左へ、右の縁は右へ向ける（角が丸いように光る）
float2 Bevel(float2 p, float2 size, float w)
{
    float2 lo = 1.0f - smoothstep(0.0f, w, p);
    float2 hi = 1.0f - smoothstep(0.0f, w, size - p);
    return hi - lo;
}

struct Surface
{
    float3 color;
    float2 tilt; // 面の上での法線の傾き
};

// 石積み。1段ごとに半分ずらす
Surface Blocks(float2 uv, float2 size, float3 color, float seed, float px)
{
    float row = floor(uv.y / size.y);
    float2 q = float2(uv.x + frac(row * 0.5f) * size.x, uv.y);
    float2 id = floor(q / size);
    float2 p = q - id * size;
    float tone = Hash(id + seed * 7.0f);
    float2 e = min(p, size - p);
    float joint = Band(min(e.x, e.y), 0.012f, px);
    float fade = saturate(0.05f / px); // 遠くでは目地の傾きを消す

    Surface s;
    s.color = color * (0.90f + 0.18f * tone) * (0.90f + 0.20f * Fbm(uv * 2.3f + tone * 9.0f));
    s.color = lerp(s.color, color * 0.62f, joint * 0.8f);
    s.tilt = Bevel(p, size, 0.05f) * 0.45f * fade;
    return s;
}

// 床。敷石の上に砂がかぶった所は、石の目が消える
void Floor(float3 wp, float px, inout Surface s)
{
    float wall = ARENA - max(abs(wp.x), abs(wp.z));
    float sand = smoothstep(0.46f, 0.66f, Fbm(wp.xz * 0.33f + 3.0f) + 0.22f * saturate(1.0f - wall / 1.6f));
    float3 sandColor = float3(0.83f, 0.73f, 0.55f) * (0.94f + 0.12f * Noise(wp.xz * 9.0f) * saturate(0.04f / px));
    s.color = lerp(s.color, sandColor, sand * 0.85f);
    s.tilt *= 1.0f - sand;
}

// 外周の壁を柱で区切った1区間。その真ん中の足元を原点にした位置と、区間ごとの乱数（扉と窓の付け方を決める）
static const float BAYS = 6.0f;

float2 BayPoint(float2 uv, float2 size)
{
    float bay = size.x / BAYS;
    return float2((frac(uv.x / bay) - 0.5f) * bay, uv.y);
}

float BayPick(float2 uv, float2 size, float seed)
{
    return Hash(float2(floor(uv.x * BAYS / size.x) + 1.0f, seed * 3.0f + 1.0f));
}

// 木の扉（下の真ん中が原点）
void Door(float2 p, float px, inout Surface s)
{
    float frame = Rect(p, float2(0.0f, 1.35f), float2(1.05f, 1.35f), px);
    float leaf = Rect(p, float2(0.0f, 1.22f), float2(0.85f, 1.22f), px);
    s.color = lerp(s.color, float3(0.70f, 0.62f, 0.50f), frame);
    float plank = frac(p.x / 0.17f) * 0.17f;
    float3 wood = float3(0.40f, 0.31f, 0.22f) * (0.85f + 0.25f * Hash(float2(floor(p.x / 0.17f), 3.0f)));
    wood *= 1.0f - 0.45f * Band(min(plank, 0.17f - plank), 0.008f, px);
    wood *= 1.0f - 0.5f * Band(abs(p.x), 0.012f, px);
    wood = lerp(wood, float3(0.27f, 0.25f, 0.23f), Band(abs(p.y - 0.55f), 0.05f, px) + Band(abs(p.y - 1.9f), 0.05f, px));
    s.color = lerp(s.color, wood, leaf);
    s.tilt *= 1.0f - frame;
    // 枠の内側の影（奥まって見せる）
    s.color *= 1.0f - 0.45f * leaf * saturate(1.0f - (2.44f - p.y) / 0.25f);
}

// よろい戸の付いた窓（窓の真ん中が原点）
void Window(float2 p, float3 shutter, float px, inout Surface s)
{
    float2 a = float2(abs(p.x), p.y);
    float sill = Rect(p, float2(0.0f, -0.72f), float2(0.62f, 0.07f), px);
    float hole = Rect(p, float2(0.0f, 0.0f), float2(0.42f, 0.65f), px);
    float leaf = Rect(a, float2(0.66f, 0.0f), float2(0.21f, 0.65f), px);
    s.color = lerp(s.color, float3(0.78f, 0.71f, 0.60f), sill);
    s.color = lerp(s.color, float3(0.17f, 0.17f, 0.18f) + 0.10f * saturate(-p.y), hole);
    float slat = frac(p.y / 0.1f) * 0.1f;
    s.color = lerp(s.color, shutter * (1.0f - 0.3f * Band(slat, 0.02f, px)), leaf);
}

// 塗り壁。s には石積みか煉瓦が入ってくる。根元は石積みのまま、上は塗りで覆い、はがれた所だけ煉瓦を見せる
static const float BASE_H = 1.05f; // 根元の石積みの高さ

void Plaster(float2 uv, float2 size, float seed, float px, inout Surface s)
{
    float3 base = lerp(float3(0.86f, 0.75f, 0.57f), float3(0.82f, 0.68f, 0.50f), Hash(float2(seed, 2.0f)));
    float rough = Fbm(uv * 0.9f + seed * 13.0f);
    float3 paint = base * (0.90f + 0.2f * rough);
    paint *= 1.0f - 0.12f * smoothstep(0.5f, 0.8f, Noise(float2(uv.x * 2.6f + seed, uv.y * 0.25f))); // 雨だれ
    float bare = smoothstep(0.62f, 0.66f, Fbm(uv * 0.55f + seed * 5.0f + 30.0f) + 0.05f * Noise(uv * 7.0f));
    if (uv.y < BASE_H)
        bare = 1.0f;
    s.color = lerp(paint, s.color, bare);
    s.tilt *= bare;
    s.color *= 1.0f - 0.25f * Band(abs(uv.y - BASE_H - 0.03f), 0.03f, px);

    // いちばん上の石の帯
    float top = size.y - uv.y;
    float cap = 1.0f - smoothstep(0.35f, 0.35f + px, top);
    s.color = lerp(s.color, float3(0.80f, 0.73f, 0.60f) * (0.95f + 0.1f * rough), cap);
    s.color *= 1.0f - 0.35f * saturate(1.0f - (top - 0.35f) / 0.22f) * (1.0f - cap);

    // 長い壁（外周）だけ、柱で区切って扉を付ける（窓は Pattern でまとめて描く）
    if (size.x > 30.0f)
    {
        float2 p = BayPoint(uv, size);
        float pillar = size.x / BAYS * 0.5f - abs(p.x);
        float pk = 1.0f - smoothstep(0.35f, 0.35f + px, pillar);
        s.color = lerp(s.color, float3(0.79f, 0.71f, 0.57f) * (0.93f + 0.14f * rough), pk * (1.0f - cap));
        s.color *= 1.0f - 0.28f * saturate(1.0f - (pillar - 0.35f) / 0.16f) * (1.0f - pk);
        s.tilt *= 1.0f - pk;
        if (BayPick(uv, size, seed) < 0.36f)
            Door(p, px, s);
    }
}

// 木箱。高さ 1.5 ずつ2段に積んだように見せる
Surface Crate(float2 uv, float2 size, float3 n, float seed, float px)
{
    float2 box = (abs(n.y) > 0.5f) ? size : float2(size.x, size.y * 0.5f);
    float2 id = floor(min(uv, size - 0.001f) / box);
    float2 p = uv - id * box;
    float2 e = min(p, box - p);
    float edge = min(e.x, e.y);
    float tone = Hash(float2(id.y * 3.0f + seed, 5.0f));
    float3 wood = lerp(float3(0.66f, 0.49f, 0.31f), float3(0.57f, 0.42f, 0.27f), tone);

    const float FRAME = 0.17f;
    const float PLANK = 0.24f;
    float k = floor(p.x / PLANK);
    float x = p.x - k * PLANK;
    float grain = Noise(float2(p.x * 26.0f, p.y * 1.7f + k * 9.0f));
    Surface s;
    s.color = wood * 0.82f * (0.86f + 0.22f * Hash(float2(k, id.y + seed))) * (0.9f + 0.2f * grain);
    s.color *= 1.0f - 0.5f * Band(min(x, PLANK - x), 0.008f, px);
    s.tilt = 0.0f;

    // 斜めの板と、まわりの枠。枠の内側は影で一段下がって見せる
    float2 dir = normalize(box);
    float diag = abs(dot(p - box * 0.5f, float2(-dir.y, dir.x)));
    float brace = 1.0f - smoothstep(0.10f, 0.10f + px, diag);
    s.color *= 1.0f - 0.3f * saturate(1.0f - (diag - 0.10f) / 0.07f);
    float3 board = wood * (0.95f + 0.15f * Noise(p * float2(5.0f, 21.0f)));
    s.color = lerp(s.color, board, brace);
    float frame = 1.0f - smoothstep(FRAME, FRAME + px, edge);
    s.color *= 1.0f - 0.35f * saturate(1.0f - (edge - FRAME) / 0.08f);
    float3 rail = wood * 1.08f * (0.92f + 0.16f * ((e.x < e.y) ? Noise(p * float2(30.0f, 3.0f)) : Noise(p * float2(3.0f, 30.0f))));
    s.color = lerp(s.color, rail, frame);

    // 角の釘
    float2 c = e - FRAME * 0.5f;
    s.color *= 1.0f - 0.5f * Band(length(c), 0.016f, px);
    s.tilt = Bevel(p, box, 0.035f) * 0.6f * saturate(0.05f / px);
    s.color *= 1.0f - 0.55f * Band(edge, 0.012f, px); // 上下の箱のすき間
    return s;
}

// 金属の箱。縁は枠、間は波板
Surface Metal(float2 uv, float2 size, float3 n, float seed, float px)
{
    float2 e = min(uv, size - uv);
    float edge = min(e.x, e.y);
    float3 paint = float3(0.47f, 0.50f, 0.42f);
    float dirt = Fbm(uv * 1.7f + seed * 11.0f);
    Surface s;
    s.color = paint * (0.90f + 0.2f * dirt);
    s.tilt = 0.0f;
    if (abs(n.y) < 0.5f)
    {
        float wave = frac(uv.x / 0.3f);
        s.tilt.x = (smoothstep(0.15f, 0.25f, wave) - smoothstep(0.35f, 0.45f, wave)
                  - smoothstep(0.65f, 0.75f, wave) + smoothstep(0.85f, 0.95f, wave)) * 0.5f * saturate(0.06f / px);
    }
    float frame = 1.0f - smoothstep(0.11f, 0.11f + px, edge);
    s.color *= 1.0f - 0.3f * saturate(1.0f - (edge - 0.11f) / 0.06f);
    s.color = lerp(s.color, paint * 1.12f, frame);
    s.tilt = lerp(s.tilt, Bevel(uv, size, 0.04f) * 0.6f, frame);
    float rust = smoothstep(0.55f, 0.75f, Fbm(uv * 3.1f + seed * 3.0f) + 0.25f * saturate(1.0f - edge / 0.2f));
    s.color = lerp(s.color, float3(0.50f, 0.35f, 0.24f), rust * 0.7f);
    return s;
}

// 壁の向こうの建物。窓は Pattern でまとめて描く
void Building(float2 uv, float2 size, float seed, inout Surface s)
{
    float3 base = lerp(float3(0.85f, 0.74f, 0.57f), float3(0.78f, 0.64f, 0.48f), Hash(float2(seed, 8.0f)));
    s.color = base * (0.92f + 0.16f * Fbm(uv * 0.7f + seed * 3.0f));
    s.color *= 1.0f - 0.25f * saturate(1.0f - abs(size.y - uv.y - 0.4f) / 0.1f);
}

// 窓を付ける所なら、その窓の真ん中から見た位置を返す。付けない所は、窓の外になる遠い値
float2 WindowPoint(int mat, float2 uv, float2 size, float3 n, float seed)
{
    float2 pane = float2(9.0f, 9.0f);
    if (mat == PLASTER && size.x > 30.0f && abs(n.y) < 0.5f && BayPick(uv, size, seed) < 0.75f)
    {
        float2 p = BayPoint(uv, size);
        pane = float2(abs(p.x) - 1.35f, p.y - 4.1f);
    }
    else if (mat == BUILDING && abs(n.y) < 0.5f)
    {
        float2 cell = float2(size.x / max(1.0f, floor(size.x / 2.6f)), 2.9f);
        float2 q = float2(uv.x, size.y - uv.y - 0.5f); // 上から数える
        float2 id = floor(q / cell);
        float2 p = q - (id + 0.5f) * cell;
        if (q.y > 0.0f && Hash(id + seed * 5.0f) < 0.8f)
            pane = float2(p.x, -p.y);
    }
    return pane;
}

// 面の上の位置 uv での、色と傾き。px は画面（焼くときは画像）の1点が、面の上で何 m か
Surface Pattern(int mat, float3 wp, float2 uv, float2 size, float3 n, float seed, float px)
{
    // 石積みの大きさと色。床の敷石・煉瓦・壁の石は、どれも同じ計算なので1回で済ませる
    float2 block = float2(0.86f, 0.5f);
    float3 stone = float3(0.79f, 0.69f, 0.53f);
    float2 at = uv;
    if (mat == FLOOR)
    {
        at = wp.xz + 40.0f;
        block = float2(1.9f, 1.25f);
        stone = float3(0.74f, 0.66f, 0.53f);
    }
    else if (mat == PLASTER && uv.y < BASE_H)
    {
        block = float2(0.95f, 0.525f);
        stone = float3(0.73f, 0.64f, 0.50f);
    }
    else if (mat == PLASTER)
    {
        block = float2(0.42f, 0.16f);
        stone = float3(0.74f, 0.57f, 0.42f);
    }
    else if (mat == STEP)
    {
        block = float2(1.0f, 0.375f);
        stone = float3(0.80f, 0.74f, 0.62f);
    }
    if (mat != FLOOR && abs(n.y) > 0.5f)
        block = float2(1.0f, 1.0f);

    Surface s = Blocks(at, block, stone, seed, px);
    [branch]
    if (mat == FLOOR)
        Floor(wp, px, s);
    else if (mat == PLASTER)
        Plaster(uv, size, seed, px, s);
    else if (mat == CRATE)
        s = Crate(uv, size, n, seed, px);
    else if (mat == METAL)
        s = Metal(uv, size, n, seed, px);
    else if (mat == BUILDING)
    {
        s.tilt = 0.0f;
        Building(uv, size, seed, s);
    }

    float2 pane = WindowPoint(mat, uv, size, n, seed);
    float3 shutter = (Hash(float2(seed, 21.0f)) < 0.5f) ? float3(0.45f, 0.50f, 0.44f) : float3(0.50f, 0.42f, 0.32f);
    if (mat == BUILDING)
        shutter = float3(0.48f, 0.44f, 0.36f);
    [branch]
    if (abs(pane.x) < 1.2f && abs(pane.y) < 1.2f)
        Window(pane, shutter, px, s);

    // 遮蔽物の角。少し明るくすり減らして、形をはっきりさせる
    if (mat >= STONE && mat <= METAL)
    {
        float2 e = min(uv, size - uv);
        s.color *= 1.0f + 0.16f * (1.0f - smoothstep(0.02f, 0.05f + px, min(e.x, e.y)));
    }
    return s;
}