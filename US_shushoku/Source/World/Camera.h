#pragma once

#include<Windows.h>
#include<SimpleMath.h>

class Camera
{
public:
    Camera();

    void Update(float deltaTime);

    DirectX::XMMATRIX GetViewMatrix() const;

    //ゲッター
    DirectX::SimpleMath::Vector3 GetForward() const;
    DirectX::SimpleMath::Vector3 GetPosition() const;
    DirectX::SimpleMath::Vector3 GetRight() const;

    /// @brief 投影行列。FOV は GameSettings から取る（オプション画面で変更可能）。
    DirectX::XMMATRIX GetProjectionMatrix(float aspect) const;
    /// @brief 指定FOVで投影行列を作る。ビューモデルなど世界と別FOVで描くもの用。
    DirectX::XMMATRIX GetProjectionMatrixFov(float aspect, float fovDegrees) const;
    /// @brief 視点の向きを直接設定する。ラウンド開始時に相手へ正対させるのに使う。
    void SetLook(float yawRadians, float pitchRadians);
    /// @brief 撃ったときの視点の跳ね。見える絵だけを動かし、狙い（GetForward）は動かさない。
    void SetViewKick(float yawRadians, float pitchRadians) { kickYaw = yawRadians; kickPitch = pitchRadians; }

    //セッター
    void SetPosition(const DirectX::SimpleMath::Vector3& pos);

private:

    DirectX::SimpleMath::Vector3 Position;
    DirectX::SimpleMath::Vector3 forward;
    // ========================================
    // カメラ位置
    // ========================================

    

    DirectX::XMFLOAT3 position =
    {
        0.0f,
        0.0f,
        -5.0f
    };

    // ========================================
    // カメラ回転
    // yaw   : 左右
    // pitch : 上下
    // ========================================

    float yaw = 0.0f;
    float pitch = 0.0f;
    float kickYaw = 0.0f;     ///< 視点の跳ね（SetViewKick）
    float kickPitch = 0.0f;

    // 前フレームマウス座標
    POINT previousMouse{};
};

