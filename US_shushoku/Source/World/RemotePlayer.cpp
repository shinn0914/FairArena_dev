#include "World/RemotePlayer.h"
#include "World/RemotePlayer.h"
#include "Render/Graphics.h"
#include "Render/DebugRenderer.h"
#include "World/Camera.h"
#include "App/Debug.h"
#include "imgui.h"
#include "Sim/Hitbox.h"
#include<chrono>
#include<cmath>

using namespace DirectX;
using namespace DirectX::SimpleMath;

/// @brief 高分解能の現在時刻(ms)。補間タイミング用（ローカル時計・送信しない）。
static double NowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

/// @brief 共有の箱をクライアントの AABB に移す。寸法はサーバーと共有の Hitbox.h から取り、
///        ここには数字を書かない（以前は3か所に書かれていて、2か所が古い値のままだった）。
static Collision::AABB ToAABB(const Hitbox::Box& b)
{
    Collision::AABB a;
    a.min = Vector3(b.minX, b.minY, b.minZ);
    a.max = Vector3(b.maxX, b.maxY, b.maxZ);
    return a;
}

struct RemoteVertex
{
    Vector3 position;
    Vector4 color;
};

RemotePlayer::RemotePlayer(Graphics& graphics, float x, float y, float z)
    : bodyCollider(this), headCollider(this)
{
    SetPosition(x, y, z);

    model.Play("Idle_Gun");   // まずは待機モーションをループ再生
    prevPos = position;

    bodyAabb = ToAABB(Hitbox::BodyBox(position.x, position.y, position.z));
    headAabb = ToAABB(Hitbox::HeadBox(position.x, position.y, position.z));

    CreateMesh(graphics);
    model.Load(graphics, "assets/Character_model/Individual Characters/glTF/Swat.gltf");
    model.HideNodeMeshes("Pistol");   // 同梱の拳銃を消し、自前のARだけ持たせる
    gunModel.Load(graphics, "assets/Gun_model/OBJ/AssaultRifle_1.obj");
}

void RemotePlayer::Update(float deltaTime)
{
    // ピークホールド減衰（時間ベース）
    jitterMs -= jitterMs * (deltaTime / (float)JITTER_TAU);
    if (jitterMs < 0.0) jitterMs = 0.0;

    Vector3 interpTarget = position;
    bool holding = false;
    // いま画面に出す相手が、サーバーの何 tick 目のものか。
    // 位置を決めたのと同じ分岐で決める。スナップショットが無い間は 0＝申告なし
    viewTick = 0.0;
    // 表示する tick。届いた時刻ではなくサーバーの tick を時間の軸にして、毎秒 60 ずつ一定に進める（Net/TickClock.h）。
    // 届いた時刻を軸にしていたときは、届き方の揺れがそのまま動きの速さのむらになり、観戦の画面が揺れた（E）
    const double renderTick = clock.Advance(NowMs(), deltaTime);

    if (!snapshots.empty())
    {
        const Snapshot& oldest = snapshots.front();
        const Snapshot& newest = snapshots.back();
        // 向き（Angle16 の raw）。位置と同じ分岐で、同じ時刻のものにする（step4b）
        float yawRaw = newest.yaw;
        float pitchRaw = newest.pitch;

        if (renderTick <= (double)oldest.tick)
        {
            interpTarget = oldest.pos;
            viewTick = (double)oldest.tick;
            yawRaw = oldest.yaw;
            pitchRaw = oldest.pitch;
        }
        else if (renderTick >= (double)newest.tick)
        {
            interpTarget = newest.pos;   // 次が届くまで待つ（外挿しない）
            holding = true;
            viewTick = (double)newest.tick;
        }
        else
        {
            for (size_t i = 0; i + 1 < snapshots.size(); ++i)
            {
                const Snapshot& s0 = snapshots[i];
                const Snapshot& s1 = snapshots[i + 1];
                if (renderTick >= (double)s0.tick && renderTick < (double)s1.tick)
                {
                    // スナップショットは tick の順に並び、同じ tick は無いので、s1 の tick は s0 より大きい
                    const float t = (float)((renderTick - (double)s0.tick) / ((double)s1.tick - (double)s0.tick));
                    interpTarget = Vector3::Lerp(s0.pos, s1.pos, t);
                    // 表示する tick がそのまま画面の tick。サーバーはこの値へ履歴を補間して
                    // 巻き戻すので、画面と判定が同じ位置を見る
                    viewTick = renderTick;
                    // 向きも同じ割合で。yaw は一周するので、差を int16 で取って近い回り方で補間する
                    yawRaw = s0.yaw + (int16_t)(uint16_t)(s1.yaw - s0.yaw) * t;
                    pitchRaw = s0.pitch + (s1.pitch - s0.pitch) * t;
                    break;
                }
            }
        }
        yaw = yawRaw * (DirectX::XM_2PI / 65536.0f);
        pitch = pitchRaw * (DirectX::XM_2PI / 65536.0f);
    }

    //  ここから閾値スムージング（分離可：この段落を消せば hold のみ）
    if (wasHolding && !holding)
    {
        Vector3 err = position - interpTarget;         // 現描画と新目標の差
        smoothError = (err.Length() < SNAP_THRESHOLD)
            ? err                    // 小さいズレ→馴染ませる（快適）
            : Vector3::Zero;         // 大きいズレ→スナップ（整合維持）
    }
    wasHolding = holding;
    smoothError *= (1.0f - (float)(deltaTime / SMOOTH_TAU));
    if (smoothError.Length() < 0.001f) smoothError = Vector3::Zero;

    position = interpTarget + smoothError;

    bodyAabb = ToAABB(Hitbox::BodyBox(position.x, position.y, position.z));
    headAabb = ToAABB(Hitbox::HeadBox(position.x, position.y, position.z));

    // 補間後の位置差分から速度を求め、再生クリップを選ぶ（見た目と一致する）
    DirectX::SimpleMath::Vector3 d = position - prevPos;
    prevPos = position;
    float speed = (deltaTime > 0.0f)
        ? sqrtf(d.x * d.x + d.z * d.z) / deltaTime : 0.0f;

    lastSpeed = speed;

    if (muzzleTimer > 0.0f) muzzleTimer -= deltaTime;

    // 射撃モーション中は移動クリップで上書きしない
    if (shootTimer > 0.0f)
    {
        shootTimer -= deltaTime;
    }
    else if (speed > 0.6f)
    {
        // 移動方向を本人の向き(yaw)基準に分解し、前後左右のクリップを選ぶ
        float fwd = d.x * sinf(yaw) + d.z * cosf(yaw);
        float rgt = d.x * cosf(yaw) - d.z * sinf(yaw);
        if (fabsf(fwd) >= fabsf(rgt)) model.Play(fwd >= 0.0f ? "Run" : "Run_Back");
        else                          model.Play(rgt >= 0.0f ? "Run_Right" : "Run_Left");
    }
    else
    {
        model.Play("Idle_Gun_Pointing");   // 前方に構えた待機。腕が上がるので銃が浮かない
    }

    model.Update(deltaTime);   // アニメ時刻を進める
}

void RemotePlayer::SetNetworkState(const Vector3& pos, int hp, uint32_t seq, uint32_t serverTick,
    uint16_t yaw16, int16_t pitch16)
{
    this->hp = hp;

    double now = NowMs();

    // ロス検知：欠番を数える（60パケット=約1秒窓）
    if (lastSeq != 0 && seq > lastSeq)
    {
        int gap = (int)(seq - lastSeq) - 1;
        if (gap > 0) lostWindow += gap;
    }
    lastSeq = seq;
    if (++recvWindow >= 60)
    {
        lossPct = 100.0 * lostWindow / (recvWindow + lostWindow);
        recvWindow = 0; lostWindow = 0;
    }

    // ジッター計測：到着間隔の移動平均とその偏差
    if (lastRecvMs > 0.0)
    {
        double interval = now - lastRecvMs;
        avgIntervalMs += (interval - avgIntervalMs) * 0.1;
        double dev = std::abs(interval - avgIntervalMs);
        jitterMs += (dev - jitterMs) * 0.1;
    }
    lastRecvMs = now;

    // 届いた時刻と tick から、表示する tick の見積もりとバッファを更新する（E）
    clock.OnArrival(serverTick, now);

    // スナップショットを tick の順に並べる。順番が入れ替わって届いたものは正しい位置へ入れ、同じ tick は捨てる
    auto it = snapshots.end();
    while (it != snapshots.begin() && (it - 1)->tick > serverTick) --it;
    if (it != snapshots.begin() && (it - 1)->tick == serverTick) return;
    snapshots.insert(it, { pos, serverTick, yaw16, pitch16 });
    while (snapshots.size() > 32)   // 古いものは間引く
        snapshots.pop_front();
}

void RemotePlayer::SnapTo(const Vector3& pos, int hp)
{
    this->hp = hp;
    position = pos;
    snapshots.clear();
    clock.Reset();
    viewTick = 0.0;   // 次の Update まで古い値が残ると、前のラウンドの tick を申告してしまう
    lastRecvMs = 0.0;
    bodyAabb = ToAABB(Hitbox::BodyBox(position.x, position.y, position.z));
    headAabb = ToAABB(Hitbox::HeadBox(position.x, position.y, position.z));

    smoothError = { 0,0,0 };
    wasHolding = false;
}

void RemotePlayer::SetReplayPose(const Vector3& pos, float yawRadians, float pitchRadians, int hp, bool jumped)
{
    snapshots.clear();   // 補間のバッファは使わない（Update は今の位置のまま置いておく）
    this->hp = hp;
    position = pos;
    yaw = yawRadians;
    pitch = pitchRadians;
    if (jumped) prevPos = pos;   // 飛ばした分を走った速さに数えない
    smoothError = { 0,0,0 };
    wasHolding = false;
    bodyAabb = ToAABB(Hitbox::BodyBox(position.x, position.y, position.z));
    headAabb = ToAABB(Hitbox::HeadBox(position.x, position.y, position.z));
}

void RemotePlayer::Draw(Graphics& graphics, Camera& camera)
{
    // 当たり判定の可視化はモデル描画の有無に関わらず出す。
    // 以前は旧描画パスの末尾にあり、モデルが読めていると return で素通りしていた。
    // 深度パスで呼ぶとワイヤーフレームがシャドウマップに焼き付くので除外する。
    if (!graphics.IsShadowPass())
    {
        DebugRenderer::DrawAABB(GetBodyAABB());
        DebugRenderer::DrawAABB(GetHeadAABB());
    }
    // モデルが読み込めていれば箱の代わりに Swat を描画
    if (model.IsLoaded())
    {
        // 輪郭の光の色で、味方（青）と敵（赤）を見分ける（step4）
        static constexpr XMFLOAT3 ALLY_RIM = { 0.3f, 0.6f, 1.0f };
        static constexpr XMFLOAT3 ENEMY_RIM = { 1.0f, 0.35f, 0.3f };
        const XMFLOAT3& rim = isAlly ? ALLY_RIM : ENEMY_RIM;

        // position は補間済み。Quaternius は原点=足元なので y はそのまま床に乗る。
        XMMATRIX world =
            XMMatrixScaling(1.0f, 1.0f, 1.0f) *
            XMMatrixRotationY(yaw + DirectX::XM_PI) *
            XMMatrixTranslation(position.x, position.y, position.z);
        model.Draw(graphics, camera, world, 0.0f, rim);

        // --- 銃アタッチ ---
        // 銃身はモデルローカルの +X（バウンディングボックス X が 3.1 と最長）
        // Z軸まわりに約69°回すと右手ボーンの指先方向を向く
        constexpr float GUN_SCALE = 0.30f;
        constexpr float GUN_ROT_Z = 1.206f;
        constexpr float MUZZLE_X = 3.136f;   // 銃口＝モデル先端(X≈2.9)のわずか先

        XMMATRIX hand;
        if (gunModel.IsLoaded() && model.GetNodeTransform("Wrist.R", hand))
        {
            XMMATRIX fix =
                XMMatrixScaling(GUN_SCALE, GUN_SCALE, GUN_SCALE) *
                XMMatrixRotationZ(GUN_ROT_Z);
            XMMATRIX gunWorld = fix * hand * world;
            gunModel.Draw(graphics, camera, gunWorld, 0.0f, rim);

            // 銃口の位置を保持しておき、マズルフラッシュをここに出す
            XMVECTOR mz = XMVector3Transform(
                XMVectorSet(MUZZLE_X, 0.0f, 0.0f, 1.0f), gunWorld);
            muzzleWorld = { XMVectorGetX(mz), XMVectorGetY(mz), XMVectorGetZ(mz) };
        }
        return;
    }

    UINT stride = sizeof(RemoteVertex);
    UINT offset = 0;

    auto context =
        graphics.GetContext();

    // VertexBuffer
    context->IASetVertexBuffers(
        0,
        1,
        vertexBuffer.GetAddressOf(),
        &stride,
        &offset);

    // InputLayout
    context->IASetInputLayout(
        graphics.GetInputLayout());

    // Topology
    context->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // Shader
    context->VSSetShader(
        graphics.GetVertexShader(),
        nullptr,
        0);

    context->PSSetShader(
        graphics.GetPixelShader(),
        nullptr,
        0);

    float blendFactor[4] = { 0,0,0,0 };

    context->OMSetBlendState(
        graphics.GetBlendState(),
        blendFactor,
        0xffffffff);

    // ConstantBuffer
    Graphics::ConstantBuffer cb;

    cb.world = XMMatrixTranspose(
       XMMatrixScaling(0.5f, 0.9f, 0.5f) *
XMMatrixTranslation(position.x, position.y + 0.9f, position.z));

    cb.view =
        XMMatrixTranspose(
            camera.
            GetViewMatrix());

    cb.projection = XMMatrixTranspose(camera.GetProjectionMatrix(graphics.GetAspectRatio()));

    context->UpdateSubresource(
        graphics.GetConstantBuffer(),
        0,
        nullptr,
        &cb,
        0,
        0);

    ID3D11Buffer* cbuffer =
        graphics.GetConstantBuffer();

    context->VSSetConstantBuffers(
        0,
        1,
        &cbuffer);

    // ========================================
    // 描画
    // 36頂点
    // ========================================

    context->Draw(36, 0);

    // 頭メッシュ描画（体と同じ頂点バッファを再利用）
    cb.world = XMMatrixTranspose(
        XMMatrixScaling(0.25f, 0.25f, 0.25f) *
        XMMatrixTranslation(position.x, position.y + 2.0f, position.z));

    context->UpdateSubresource(graphics.GetConstantBuffer(), 0, nullptr, &cb, 0, 0);
    context->Draw(36, 0);
}

Collision::AABB RemotePlayer::GetBodyAABB() const { return bodyAabb; }
Collision::AABB RemotePlayer::GetHeadAABB() const { return headAabb; }

RemotePlayerBodyCollider* RemotePlayer::GetBodyCollider() { return &bodyCollider; }
RemotePlayerHeadCollider* RemotePlayer::GetHeadCollider() { return &headCollider; }
void RemotePlayer::Damage(int value)
{
    hp -= value;
    if (hp <= 0) { hp = 0; dead = true; }
    Debug::Log("RemotePlayer HP : " + std::to_string(hp));
}

bool RemotePlayer::IsDead() const { return dead; }
int RemotePlayer::GetHP() const { return hp; }



void RemotePlayer::CreateMesh(Graphics& graphics)
{
    
    RemoteVertex vertices[] =
    {
        // 前面

        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        // 背面
        { Vector3(-1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1, 1,1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,1), Vector4(0,1,1,1) },

        { Vector3(-1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1,-1,1), Vector4(0,1,1,1) },
        { Vector3(1, 1,1), Vector4(0,1,1,1) },

        // 左
        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },

        // 右
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1, 1), Vector4(0,1,1,1) },

        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1, 1, 1), Vector4(0,1,1,1) },
        { Vector3(1,-1, 1), Vector4(0,1,1,1) },

        // 上
        { Vector3(-1,1,-1), Vector4(0,1,1,1) },
        { Vector3(-1,1, 1), Vector4(0,1,1,1) },
        { Vector3(1,1, 1), Vector4(0,1,1,1) },

        { Vector3(-1,1,-1), Vector4(0,1,1,1) },
        { Vector3(1,1, 1), Vector4(0,1,1,1) },
        { Vector3(1,1,-1), Vector4(0,1,1,1) },

        // 下
        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(-1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },

        { Vector3(-1,-1, 1), Vector4(0,1,1,1) },
        { Vector3(1,-1,-1), Vector4(0,1,1,1) },
        { Vector3(1,-1, 1), Vector4(0,1,1,1) },

    };

    D3D11_BUFFER_DESC bd = {};

    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(vertices);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA data = {};

    data.pSysMem = vertices;

    graphics.GetDevice()->CreateBuffer(
        &bd,
        &data,
        &vertexBuffer);
}

void RemotePlayer::OnFired()
{
    // 移動中かどうかで撃ち分ける。連射でも restart=true で頭から鳴らし直す
    model.Play(lastSpeed > 0.6f ? "Run_Shoot" : "Gun_Shoot", false, true);
    shootTimer = SHOOT_HOLD;
    muzzleTimer = MUZZLE_TIME;
    muzzleRoll = (float)(rand() % 628) * 0.01f;   // ランダムに
}

DirectX::SimpleMath::Vector3 RemotePlayer::GetMuzzlePosition() const
{
    return muzzleWorld;   // Draw で銃の行列から求めた実際の銃口
}