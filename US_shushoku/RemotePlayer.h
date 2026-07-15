#pragma once
#include "GameObject.h"
#include "Collider.h"
#include "RemotePlayerBodyCollider.h"
#include "RemotePlayerHeadCollider.h"
#include <SimpleMath.h>
#include<d3d11.h>
#include<wrl/client.h>
#include<deque>

class Graphics;
class Camera;

class RemotePlayer : public GameObject
{
public:
    RemotePlayer(Graphics& graphics, float x, float y, float z);

    void Update(float deltaTime) override;
    void Draw(Graphics& graphics, Camera& camera) override;

    // ネットワーク受信した位置・HP をここに書き込む
    void SetNetworkState(
        const DirectX::SimpleMath::Vector3& pos,
        int hp);

    /// @brief 補間せず即座に配置する（リスポーン用。バッファをクリアしてスナップ）。
    void SnapTo(const DirectX::SimpleMath::Vector3& pos, int hp);

    /// @brief 現在の適応補間遅延(ms)。ImGui デバッグ表示用。
    double GetBufferMs() const { return bufferDelayMs; }
    /// @brief 計測ジッター(ms)。ImGui デバッグ表示用。
    double GetJitterMs() const { return jitterMs; }

    Collision::AABB GetBodyAABB() const;
    Collision::AABB GetHeadAABB() const;

    RemotePlayerBodyCollider* GetBodyCollider();
    RemotePlayerHeadCollider* GetHeadCollider();

    void Damage(int value);
    bool IsDead() const;
    int GetHP() const;

private:
    void CreateMesh(Graphics& graphics);

    Collision::AABB bodyAabb;
    Collision::AABB headAabb;

    RemotePlayerBodyCollider bodyCollider;
    RemotePlayerHeadCollider headCollider;

    int hp = 100;
    bool dead = false;

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;

    /// @brief 補間用スナップショット（受信位置＋ローカル受信時刻）。
    struct Snapshot
    {
        DirectX::SimpleMath::Vector3 pos; ///< 受信ワールド座標
        double recvTimeMs;                ///< 受信時刻（ローカル高分解能時計, ms）
    };
    std::deque<Snapshot> snapshots;   ///< 補間バッファ
    double bufferDelayMs = 50.0;      ///< 現在の適応補間遅延(ms)
    double jitterMs = 0.0;      ///< 計測ジッター(ms)
    double avgIntervalMs = 16.6;     ///< パケット到着間隔の移動平均(ms, 60tick想定)
    double lastRecvMs = 0.0;      ///< 直近の受信時刻(ms, 0=未受信)

    static constexpr double MIN_BUFFER_MS = 80.0;   ///< 最小バッファ（約2tick）
    static constexpr double MAX_BUFFER_MS = 200.0;  ///< 最大バッファ
    static constexpr double MAX_EXTRAP_MS = 250.0;  ///< 外挿の上限
    static constexpr double BUFFER_STEP_MS = 5.0;   ///< バッファ変化のフレーム上限
};

