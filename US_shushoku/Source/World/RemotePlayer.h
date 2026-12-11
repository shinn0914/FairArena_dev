#pragma once
#include "World/GameObject.h"
#include "Collision/Collider.h"
#include "Collision/RemotePlayerBodyCollider.h"
#include "Collision/RemotePlayerHeadCollider.h"
#include"Render/Model.h"
#include <cstdint>
#include <SimpleMath.h>
#include<d3d11.h>
#include<wrl/client.h>
#include<deque>
#include "Net/TickClock.h"

class Graphics;
class Camera;

class RemotePlayer : public GameObject
{
public:
    RemotePlayer(Graphics& graphics, float x, float y, float z);

    void Update(float deltaTime) override;
    void Draw(Graphics& graphics, Camera& camera) override;

    // ネットワーク受信した位置・HP・向きをここに書き込む。
    // 向き（Angle16 の raw）も位置と同じく補間する。観戦の視点が、位置と同じ時刻の向きになる（step4b）
    void SetNetworkState(
        const DirectX::SimpleMath::Vector3& pos,
        int hp, uint32_t seq, uint32_t serverTick,
        uint16_t yaw16, int16_t pitch16);

    /// @brief 補間せず即座に配置する（リスポーン用。バッファをクリアしてスナップ）。
    void SnapTo(const DirectX::SimpleMath::Vector3& pos, int hp);

    /// @brief リプレイの再生（R3b）：補間は再生の係が行うので、決まった姿をそのまま置く（バッファと時計は使わない）。
    ///        Update は前のフレームとの位置の差で歩きの動きを選ぶ。jumped（時刻を飛ばした）なら差を数えない
    void SetReplayPose(const DirectX::SimpleMath::Vector3& pos, float yawRadians, float pitchRadians, int hp, bool jumped);

    /// @brief 補間のバッファ(ms)。いちばん早く届く場合より、どれだけ前の tick を出しているか。
    ///        ImGui のデバッグ表示と、サーバーへ送る補間の遅れに使う
    double GetBufferMs() const { return clock.BufferMs(); }
    /// @brief 計測ジッター(ms)。ImGui デバッグ表示用。
    double GetJitterMs() const { return jitterMs; }
    /// @brief 最後の Update で出した位置の、サーバー tick（小数あり）。
    ///        0 は知らせるものが無い（まだスナップショットが無い）。
    double GetViewTick() const { return viewTick; }

    Collision::AABB GetBodyAABB() const;
    Collision::AABB GetHeadAABB() const;

    RemotePlayerBodyCollider* GetBodyCollider();
    RemotePlayerHeadCollider* GetHeadCollider();

    void Damage(int value);
    bool IsDead() const;
    int GetHP() const;
    void SetYaw(float radians) { yaw = radians; }
    /// @brief 補間した向き（ラジアン）。観戦のカメラに使う
    float GetYaw() const { return yaw; }
    float GetPitch() const { return pitch; }
    /// @brief 味方か（輪郭の光の色が、味方は青・敵は赤になる。step4）
    void SetAlly(bool ally) { isAlly = ally; }
    bool IsAlly() const { return isAlly; }

    /// @brief 直近フレームの水平移動速度。足音の再生判定に使う。
    float GetSpeed() const { return lastSpeed; }

    /// @brief 直近窓のパケットロス率(%)。ImGuiデバッグ用。
    double GetLossPct() const { return lossPct; }

    /// @brief 相手が発砲した瞬間に呼ぶ。射撃モーションを頭から再生する。
    void OnFired();

    /// @brief 銃口のおおよそのワールド座標。マズルフラッシュの位置に使う。
    DirectX::SimpleMath::Vector3 GetMuzzlePosition() const;
    /// @brief マズルフラッシュの残り時間(s)。0 より大きい間だけ光らせる。
    float GetMuzzleTimer() const { return muzzleTimer; }
    /// @brief 発砲ごとに変わる面内回転(rad)。同じ絵の繰り返しに見せない。
    float GetMuzzleRoll() const { return muzzleRoll; }

private:
    void CreateMesh(Graphics& graphics);

    Collision::AABB bodyAabb;
    Collision::AABB headAabb;

    RemotePlayerBodyCollider bodyCollider;
    RemotePlayerHeadCollider headCollider;

    Model model;

    Model gunModel;   ///< 相手が持つ銃

    int hp = 100;
    bool dead = false;
    float yaw = 0.0f;
    float pitch = 0.0f;     ///< 上下の向き（ラジアン、上が正）
    bool  isAlly = false;   ///< 味方か

    float lastSpeed = 0.0f;

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexBuffer;

    float shootTimer = 0.0f;   ///< 射撃モーションを移動クリップより優先する残り時間(s)
    static constexpr float SHOOT_HOLD = 0.2f;  ///< 連射間隔(0.1s)の2発分だけ保つ

    float muzzleTimer = 0.0f;   ///< マズルフラッシュの残り時間(s)
    float muzzleRoll = 0.0f;    ///< マズルフラッシュの面内回転(rad)
    static constexpr float MUZZLE_TIME = 0.045f;  ///< 光っている時間(s)

    /// @brief 補間用スナップショット（届いた位置と、その位置が属するサーバー tick）。
    struct Snapshot
    {
        DirectX::SimpleMath::Vector3 pos;
        uint32_t tick;      ///< この位置が属するサーバー tick
        uint16_t yaw;       ///< 向き（Angle16 の raw）
        int16_t  pitch;     ///< 上下の向き（Angle16 の raw、上が正）
    };
    std::deque<Snapshot> snapshots;   ///< 補間バッファ（tick の順。同じ tick は無い）
    TickClock clock;                  ///< 表示する tick とバッファを決める（サーバーの tick を時間の軸にする。E）
    double viewTick = 0.0;            ///< 画面に出しているサーバー tick（小数あり）。0 は無し
    double jitterMs = 0.0;      ///< 計測ジッター(ms)。ImGui のデバッグ表示だけ
    double avgIntervalMs = 16.6;     ///< パケット到着間隔の移動平均(ms, 60tick想定)
    double lastRecvMs = 0.0;      ///< 直近の受信時刻(ms, 0=未受信)

    static constexpr double MAX_EXTRAP_MS = 250.0;  ///< 外挿の上限

    DirectX::SimpleMath::Vector3 prevPos = { 0,0,0 };  ///< 速度推定用（前フレーム位置）

    // D: ロス検知（連番の欠番を60パケット窓でカウント）
    uint32_t lastSeq = 0;
    int    recvWindow = 0;
    int    lostWindow = 0;
    double lossPct = 0.0;

    // D: hold復帰の閾値スムージング
    DirectX::SimpleMath::Vector3 smoothError = { 0,0,0 };
    bool wasHolding = false;

    static constexpr double JITTER_TAU = 0.5;       ///< ピークホールド減衰時定数(s)
    static constexpr double SMOOTH_TAU = 0.15;      ///< スムージング減衰時定数(s)
    static constexpr float  SNAP_THRESHOLD = 0.5f;  ///< これ以上のズレはスナップ(m)

    /// @brief 直近の描画で求めた銃口のワールド座標
    mutable DirectX::SimpleMath::Vector3 muzzleWorld{ 0.0f, 0.0f, 0.0f };
};

