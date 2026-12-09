#include "Scene/TitleEffects.h"
#include <algorithm>
#include <cmath>
#include "Render/Graphics.h"
#include "Render/Billboard.h"
#include "World/Camera.h"
#include "Sim/Fixed.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

namespace
{
    // 会場（World が作る床と壁の内側の面）
    constexpr float FLOOR_Y = -1.0f;
    constexpr float ARENA_HALF = 19.0f;   ///< 壁の内側の面は x・z とも ±19
    constexpr float WALL_TOP = 5.0f;      ///< 壁の高さ。これより上を越えて出る弾は当たらない

    constexpr float STEP = 1.0f / 120.0f; ///< 薬莢と火花を進める刻み（速く動いても床を抜けないように）
    constexpr float GRAVITY = 9.8f;

    // 薬莢（本物の 5.56mm より 2.5 倍ほど大きく。離れたカメラからでも見えるように）
    constexpr int   CASING_SIDES = 8;
    constexpr float CASING_LENGTH = 0.11f;
    constexpr float CASING_RADIUS = 0.022f;
    constexpr float CASING_BOUNCE = 0.35f;    ///< 跳ね返り（面の向きの速さを残す割合）
    constexpr float CASING_FRICTION = 0.35f;  ///< 当たるたびに、面に沿った速さを落とす割合
    constexpr float REST_SPEED = 0.4f;        ///< 床でこれより遅くなったら寝かせて止める
    constexpr float EJECT_BACK = 0.55f;       ///< 薬莢が出る所（排莢口）。銃口からの後ろへの距離
    constexpr size_t MAX_CASINGS = 192;

    // 火花
    constexpr int   IMPACT_SPARKS = 16;
    constexpr int   MUZZLE_SPARKS = 5;
    constexpr float SPARK_DRAG = 1.5f;        ///< 空気で遅くなる割合(1/s)
    constexpr float SPARK_STREAK = 0.03f;     ///< 光の尾の長さ（速さ × この秒数）
    constexpr size_t MAX_SPARKS = 800;
    constexpr float FLASH_TIME = 0.07f;       ///< 当たった瞬間の光
    constexpr float EMBER_TIME = 0.5f;        ///< 当たった所が赤く残る時間

    /// Common.hlsli の LIGHT_DIR と同じ（薬莢のきらめきに使う）
    const Vector3 LIGHT_DIR = Vector3(0.55f, 0.7f, 0.4f) / Vector3(0.55f, 0.7f, 0.4f).Length();

    struct CasingVertex { Vector3 position; Vector4 color; };

    /// @brief 線（p から d の向き）が箱に入る所。箱の外から入るときだけ true。n は入った面の外向き
    bool RayEnter(const Vector3& p, const Vector3& d, const Vector3& lo, const Vector3& hi, float& t, Vector3& n)
    {
        const float P[3] = { p.x, p.y, p.z }, D[3] = { d.x, d.y, d.z };
        const float LO[3] = { lo.x, lo.y, lo.z }, HI[3] = { hi.x, hi.y, hi.z };
        const Vector3 AXES[3] = { Vector3::UnitX, Vector3::UnitY, Vector3::UnitZ };
        float tIn = 0.0f, tOut = 1e9f;
        for (int a = 0; a < 3; ++a)
        {
            if (fabsf(D[a]) < 1e-6f)
            {
                if (P[a] < LO[a] || P[a] > HI[a]) return false;   // この軸に平行で、箱の幅の外
                continue;
            }
            float t0 = (LO[a] - P[a]) / D[a];
            float t1 = (HI[a] - P[a]) / D[a];
            float sign = -1.0f;   // 小さい側の面から入る（外向きは -軸）
            if (t0 > t1) { std::swap(t0, t1); sign = 1.0f; }
            if (t0 > tIn) { tIn = t0; n = AXES[a] * sign; }
            tOut = (std::min)(tOut, t1);
            if (tIn > tOut) return false;
        }
        if (tIn <= 0.0f) return false;   // 箱の中から撃った（当たりにしない）
        t = tIn;
        return true;
    }

    /// @brief 球（中心 p・半径 r）が箱にめり込んでいたら外へ出す。n は押し出した向き
    bool PushOut(Vector3& p, float r, const Vector3& lo, const Vector3& hi, Vector3& n)
    {
        const Vector3 c(std::clamp(p.x, lo.x, hi.x), std::clamp(p.y, lo.y, hi.y), std::clamp(p.z, lo.z, hi.z));
        const Vector3 d = p - c;
        const float dist2 = d.LengthSquared();
        if (dist2 > r * r) return false;
        if (dist2 > 1e-10f)
        {
            n = d / sqrtf(dist2);
            p = c + n * r;
            return true;
        }
        // 中心が箱の中：いちばん浅い面から出す
        const float depth[6] = { p.x - lo.x, hi.x - p.x, p.y - lo.y, hi.y - p.y, p.z - lo.z, hi.z - p.z };
        const int k = (int)(std::min_element(depth, depth + 6) - depth);
        const Vector3 NS[6] = { -Vector3::UnitX, Vector3::UnitX, -Vector3::UnitY, Vector3::UnitY, -Vector3::UnitZ, Vector3::UnitZ };
        n = NS[k];
        p += n * (depth[k] + r);
        return true;
    }
}

void TitleEffects::Initialize(Graphics& g)
{
    // 八角柱。長さの向きは +X。+X の端は口（中が空なので暗く）、-X の端は底
    const Vector4 BRASS(0.95f, 0.7f, 0.3f, 1.0f);
    const Vector4 BASE(0.8f, 0.55f, 0.22f, 1.0f);
    const Vector4 MOUTH(0.3f, 0.2f, 0.1f, 1.0f);
    const float h = CASING_LENGTH * 0.5f;
    std::vector<CasingVertex> v;
    for (int k = 0; k < CASING_SIDES; ++k)
    {
        const float a0 = XM_2PI * k / CASING_SIDES;
        const float a1 = XM_2PI * (k + 1) / CASING_SIDES;
        const Vector3 c0(0.0f, CASING_RADIUS * cosf(a0), CASING_RADIUS * sinf(a0));
        const Vector3 c1(0.0f, CASING_RADIUS * cosf(a1), CASING_RADIUS * sinf(a1));
        const Vector3 back(-h, 0.0f, 0.0f), front(h, 0.0f, 0.0f);
        // 横の面（外から見て時計回り）
        v.push_back({ back + c0, BRASS });  v.push_back({ front + c1, BRASS }); v.push_back({ front + c0, BRASS });
        v.push_back({ back + c0, BRASS });  v.push_back({ back + c1, BRASS });  v.push_back({ front + c1, BRASS });
        // 口と底
        v.push_back({ front, MOUTH }); v.push_back({ front + c0, MOUTH }); v.push_back({ front + c1, MOUTH });
        v.push_back({ back, BASE });   v.push_back({ back + c1, BASE });   v.push_back({ back + c0, BASE });
    }
    vertexCount = (UINT)v.size();

    D3D11_BUFFER_DESC bd = {};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = (UINT)(sizeof(CasingVertex) * v.size());
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = v.data();
    g.GetDevice()->CreateBuffer(&bd, &data, vertexBuffer.ReleaseAndGetAddressOf());
}

void TitleEffects::SetObstacles(const MapDataPacket& map)
{
    // Obstacle と同じ、中心と半分の大きさ
    boxes.clear();
    for (int i = 0; i < map.count; ++i)
    {
        const MapObstacle& o = map.obstacles[i];
        const Vector3 c(Fixed::FromRaw(o.cx).ToFloat(), Fixed::FromRaw(o.cy).ToFloat(), Fixed::FromRaw(o.cz).ToFloat());
        const Vector3 e(Fixed::FromRaw(o.hx).ToFloat(), Fixed::FromRaw(o.hy).ToFloat(), Fixed::FromRaw(o.hz).ToFloat());
        boxes.push_back({ c - e, c + e });
    }
}

void TitleEffects::Clear()
{
    casings.clear();
    oldest = 0;
    sparks.clear();
    impacts.clear();
}

float TitleEffects::Rand(float a, float b)
{
    return std::uniform_real_distribution<float>(a, b)(rng);
}

Vector3 TitleEffects::RandomDir()
{
    // 球の中の点を選び直して、長さ 1 にする（向きがかたよらない）
    for (;;)
    {
        const Vector3 p(Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f));
        const float len2 = p.LengthSquared();
        if (len2 > 0.01f && len2 <= 1.0f) return p / sqrtf(len2);
    }
}

void TitleEffects::OnShot(const Vector3& muzzle, const Vector3& from, const Vector3& dir, float bulletSpeed)
{
    // 弾が当たる所を撃った時に求めておき、弾が着く時刻に火花を出す（曳光弾が壁で消えるのと同じ時刻）
    Impact im{};
    float dist = 0.0f;
    if (FindHit(from, dir, im.pos, im.normal, dist))
    {
        im.dir = dir;
        im.wait = dist / bulletSpeed;
        im.age = -1.0f;
        impacts.push_back(im);
    }

    // 銃口の火花：撃った向きへ、細く速く
    for (int k = 0; k < MUZZLE_SPARKS; ++k)
    {
        Vector3 d = dir + RandomDir() * 0.3f;
        d.Normalize();
        AddSpark(muzzle, d * Rand(5.0f, 11.0f), Rand(0.04f, 0.1f), 0.025f);
    }

    // 薬莢：排莢口から右上へはじき出す。銃身と同じ向きで出て、横に回りながら落ちる
    Vector3 right = Vector3::UnitY.Cross(dir);   // 左手系なので、上 × 前 が右
    if (right.LengthSquared() < 1e-6f) right = Vector3::UnitX;
    right.Normalize();
    Casing c;
    c.pos = muzzle - dir * EJECT_BACK + right * 0.04f;
    c.vel = right * Rand(1.6f, 2.4f) + Vector3::UnitY * Rand(1.4f, 2.2f) - dir * Rand(0.2f, 0.6f);
    c.rot = Quaternion::FromToRotation(Vector3::UnitX, dir);
    c.spin = Vector3::UnitY * Rand(15.0f, 25.0f) + RandomDir() * 6.0f;
    if (casings.size() < MAX_CASINGS) casings.push_back(c);
    else
    {
        casings[oldest] = c;   // いちばん古い（とっくに床で寝ている）ものを置き換える
        oldest = (oldest + 1) % MAX_CASINGS;
    }
}

bool TitleEffects::FindHit(const Vector3& from, const Vector3& dir, Vector3& point, Vector3& normal, float& dist) const
{
    // 会場の中から出る所：x・y・z それぞれ、進む側の面までの距離のうち、いちばん近い面
    float best = 1e9f;
    auto exitAxis = [&](float p, float d, float lo, float hi, const Vector3& axis)
        {
            if (d > 1e-6f && (hi - p) / d < best) { best = (hi - p) / d; normal = -axis; }
            if (d < -1e-6f && (lo - p) / d < best) { best = (lo - p) / d; normal = axis; }
        };
    exitAxis(from.x, dir.x, -ARENA_HALF, ARENA_HALF, Vector3::UnitX);
    exitAxis(from.y, dir.y, FLOOR_Y, WALL_TOP, Vector3::UnitY);
    exitAxis(from.z, dir.z, -ARENA_HALF, ARENA_HALF, Vector3::UnitZ);
    bool hit = (best < 1e9f && normal.y > -0.5f);   // 上の面から出る＝壁を越えて飛んでいく

    // 遮蔽物：それより手前で箱に入れば、そちらに当たる
    for (const Box& b : boxes)
    {
        float t;
        Vector3 n;
        if (RayEnter(from, dir, b.min, b.max, t, n) && t < best)
        {
            best = t;
            normal = n;
            hit = true;
        }
    }
    if (!hit) return false;
    dist = best;
    point = from + dir * best;
    return true;
}

void TitleEffects::Burst(const Impact& im)
{
    // 弾の向きを面で折り返した向きと、面の外向きの間あたりへ散る
    const Vector3 refl = im.dir - im.normal * (2.0f * im.dir.Dot(im.normal));
    for (int k = 0; k < IMPACT_SPARKS; ++k)
    {
        Vector3 d = refl * 0.6f + im.normal * 0.6f + RandomDir() * 0.7f;
        if (d.Dot(im.normal) < 0.05f) d -= im.normal * (d.Dot(im.normal) * 2.0f - 0.05f);   // 面の中へは行かない
        d.Normalize();
        AddSpark(im.pos + im.normal * 0.03f, d * Rand(3.5f, 10.0f), Rand(0.25f, 0.7f), Rand(0.035f, 0.06f));
    }
}

void TitleEffects::AddSpark(const Vector3& pos, const Vector3& vel, float life, float width)
{
    if (sparks.size() >= MAX_SPARKS) return;   // 多すぎるときは出さない
    sparks.push_back({ pos, vel, life, life, width });
}

void TitleEffects::Update(float dt)
{
    dt = (std::min)(dt, 0.1f);

    // 弾が着いたら火花を散らす。着いた後も少しの間、当たった所を光らせる
    for (Impact& im : impacts)
    {
        if (im.age >= 0.0f) im.age += dt;
        else if ((im.wait -= dt) <= 0.0f)
        {
            Burst(im);
            im.age = 0.0f;
        }
    }
    impacts.erase(std::remove_if(impacts.begin(), impacts.end(),
        [](const Impact& im) { return im.age > EMBER_TIME; }), impacts.end());

    stepLeft += dt;
    while (stepLeft >= STEP)
    {
        Step(STEP);
        stepLeft -= STEP;
    }
}

void TitleEffects::Step(float h)
{
    // 薬莢：重力で落ちながら回り、当たったら跳ね返る
    for (Casing& c : casings)
    {
        if (c.resting) continue;
        c.vel.y -= GRAVITY * h;
        c.pos += c.vel * h;
        const float w = c.spin.Length();
        if (w > 1e-4f)
        {
            c.rot = c.rot * Quaternion::CreateFromAxisAngle(c.spin / w, w * h);   // 今の向きに、ワールドの軸での回転を足す
            c.rot.Normalize();
        }
        Collide(c);
    }

    // 火花：重力と空気で遅くなりながら飛ぶ。床では弱く跳ねて滑る
    for (size_t i = 0; i < sparks.size();)
    {
        Spark& s = sparks[i];
        s.life -= h;
        if (s.life <= 0.0f)
        {
            s = sparks.back();
            sparks.pop_back();
            continue;
        }
        s.vel.y -= GRAVITY * h;
        s.vel -= s.vel * (SPARK_DRAG * h);
        s.pos += s.vel * h;
        if (s.pos.y < FLOOR_Y && s.vel.y < 0.0f)
        {
            s.pos.y = FLOOR_Y;
            s.vel = Vector3(s.vel.x * 0.6f, -s.vel.y * 0.3f, s.vel.z * 0.6f);
        }
        ++i;
    }
}

void TitleEffects::Collide(Casing& c)
{
    const float r = CASING_RADIUS;
    if (c.pos.y < FLOOR_Y + r) { c.pos.y = FLOOR_Y + r;     Bounce(c, Vector3::UnitY); }
    if (c.pos.x < -ARENA_HALF + r) { c.pos.x = -ARENA_HALF + r; Bounce(c, Vector3::UnitX); }
    if (c.pos.x > ARENA_HALF - r) { c.pos.x = ARENA_HALF - r;  Bounce(c, -Vector3::UnitX); }
    if (c.pos.z < -ARENA_HALF + r) { c.pos.z = -ARENA_HALF + r; Bounce(c, Vector3::UnitZ); }
    if (c.pos.z > ARENA_HALF - r) { c.pos.z = ARENA_HALF - r;  Bounce(c, -Vector3::UnitZ); }
    for (const Box& b : boxes)
    {
        Vector3 n;
        if (PushOut(c.pos, r, b.min, b.max, n)) Bounce(c, n);
    }
}

void TitleEffects::Bounce(Casing& c, const Vector3& n)
{
    if (c.resting) return;
    const float vn = c.vel.Dot(n);
    if (vn >= 0.0f) return;   // もう離れていく途中
    const Vector3 vt = c.vel - n * vn;
    c.vel = vt * (1.0f - CASING_FRICTION) - n * (vn * CASING_BOUNCE);
    c.spin = c.spin * 0.5f + RandomDir() * (-vn * 20.0f);   // 当たった勢いで、回り方が変わる

    // 床か箱の上で遅くなったら、横に寝かせて止める（長さの向きを水平にし、軸まわりの向きはでたらめ）
    if (n.y > 0.7f && c.vel.Length() < REST_SPEED)
    {
        const Vector3 a = Vector3::Transform(Vector3::UnitX, c.rot);
        c.rot = Quaternion::CreateFromAxisAngle(Vector3::UnitX, Rand(0.0f, XM_2PI))
            * Quaternion::CreateFromAxisAngle(Vector3::UnitY, atan2f(-a.z, a.x));
        c.vel = Vector3::Zero;
        c.spin = Vector3::Zero;
        c.resting = true;
    }
}

void TitleEffects::DrawCasings(Graphics& g, Camera& camera)
{
    if (casings.empty() || !vertexBuffer) return;

    // Obstacle と同じ描き方（影の深度パスでは、g が深度用のシェーダーを返す）
    auto ctx = g.GetContext();
    UINT stride = sizeof(CasingVertex), offset = 0;
    ctx->IASetVertexBuffers(0, 1, vertexBuffer.GetAddressOf(), &stride, &offset);
    ctx->IASetInputLayout(g.GetInputLayout());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g.GetVertexShader(), nullptr, 0);
    ctx->PSSetShader(g.GetPixelShader(), nullptr, 0);
    ID3D11Buffer* cbuffer = g.GetConstantBuffer();
    ctx->VSSetConstantBuffers(0, 1, &cbuffer);

    Graphics::ConstantBuffer cb;
    cb.view = XMMatrixTranspose(camera.GetViewMatrix());
    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(g.GetAspectRatio()));
    for (const Casing& c : casings)
    {
        cb.world = XMMatrixTranspose(Matrix::CreateFromQuaternion(c.rot) * Matrix::CreateTranslation(c.pos));
        ctx->UpdateSubresource(cbuffer, 0, nullptr, &cb, 0, 0);
        ctx->Draw(vertexCount, 0);
    }
}

void TitleEffects::DrawSparks(Graphics& g, Camera& camera)
{
    // 火花：白から橙、赤へ冷めながら消える。速さの向きに伸ばして、飛んでいる線に見せる
    for (const Spark& s : sparks)
    {
        const float t = s.life / s.maxLife;   // 1（出たとき）→ 0（消える）
        const XMFLOAT4 color(1.0f, 0.35f + 0.6f * t, 0.1f + 0.7f * t * t, (std::min)(1.0f, t * 3.0f));
        const Vector3 tail = s.pos - s.vel * SPARK_STREAK;
        if (s.vel.LengthSquared() > 0.01f)
            Billboard::DrawStretched(g, camera, { tail.x, tail.y, tail.z }, { s.pos.x, s.pos.y, s.pos.z }, s.width, color);
        else
            Billboard::Draw(g, camera, { s.pos.x, s.pos.y, s.pos.z }, s.width * 3.0f, color);
    }

    // 当たった所：瞬間の白い光と、その後に少し残る赤い光
    for (const Impact& im : impacts)
    {
        if (im.age < 0.0f) continue;
        const Vector3 p = im.pos + im.normal * 0.05f;
        if (im.age < FLASH_TIME)
            Billboard::Draw(g, camera, { p.x, p.y, p.z }, 0.9f, { 1.0f, 0.9f, 0.6f, 1.0f - im.age / FLASH_TIME });
        const float e = 1.0f - im.age / EMBER_TIME;
        Billboard::Draw(g, camera, { p.x, p.y, p.z }, 0.25f, { 1.0f, 0.45f, 0.12f, e * e * 0.8f });
    }

    // 薬莢のきらめき：円柱は、光とカメラの間の向きが軸と直角になったときに光る。回りながら飛ぶと瞬く
    const Vector3 eye = camera.GetPosition();
    for (const Casing& c : casings)
    {
        Vector3 toEye = eye - c.pos;
        toEye.Normalize();
        Vector3 half = LIGHT_DIR + toEye;
        half.Normalize();
        const Vector3 axis = Vector3::Transform(Vector3::UnitX, c.rot);
        const float glint = powf(1.0f - fabsf(axis.Dot(half)), 40.0f) * (c.resting ? 0.4f : 0.9f);
        if (glint > 0.02f)
            Billboard::Draw(g, camera, { c.pos.x, c.pos.y, c.pos.z }, 0.16f, { 1.0f, 0.85f, 0.55f, glint });
    }
}