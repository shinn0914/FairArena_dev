#include "World/Camera.h"
#include"App/Input.h"
#include"App/GameSettings.h"
#include <algorithm>

using namespace DirectX;

Camera::Camera()
{
    //previousMouse = Input::GetMousePosition();
}

void Camera::Update(float deltaTime)
{
    LONG mouseX;
    LONG mouseY;

    Input::GetMouseDelta(mouseX, mouseY);

    float deltaX = (float)mouseX;
    float deltaY = (float)mouseY;

    if (Input::IsMouseCaptured())
    {
        float sensitivity = GameSettings::Get().mouseSensitivity;

        yaw += deltaX * sensitivity;
        pitch -= deltaY * sensitivity;

        if (pitch > XM_PIDIV2 - 0.01f)
        {
            pitch = XM_PIDIV2 - 0.01f;
        }

        if (pitch < -XM_PIDIV2 + 0.01f)
        {
            pitch = -XM_PIDIV2 + 0.01f;
        }
    }

    // forward更新
    forward.x = cosf(pitch) * sinf(yaw);
    forward.y = sinf(pitch);
    forward.z = cosf(pitch) * cosf(yaw);

    forward.Normalize();

    XMFLOAT3 moveForward;

    moveForward.x = sinf(yaw);
    moveForward.y = 0.0f;
    moveForward.z = cosf(yaw);

    XMFLOAT3 right;

    right.x = sinf(yaw - XM_PIDIV2);
    right.y = 0.0f;
    right.z = cosf(yaw - XM_PIDIV2);



}

XMMATRIX Camera::GetViewMatrix() const
{
    // ========================================
    // 視線方向計算
    // ========================================

    XMVECTOR eye =
        XMLoadFloat3(&position);

    // 撃ったときの跳ねを足す。真上を越えると絵がひっくり返るので、Update と同じところで止める
    const float viewYaw = yaw + kickYaw;
    const float viewPitch = (std::min)(pitch + kickPitch, XM_PIDIV2 - 0.01f);

    XMVECTOR forward =
        XMVectorSet(
            cosf(viewPitch) * sinf(viewYaw),
            sinf(viewPitch),
            cosf(viewPitch) * cosf(viewYaw),
            0.0f);

    XMVECTOR focus =
        eye + forward;

    XMVECTOR up =
        XMVectorSet(0, 1, 0, 0);

    // ========================================
    // ViewMatrix生成
    // ========================================

    return XMMatrixLookAtLH(
        eye,
        focus,
        up);
}

DirectX::SimpleMath::Vector3 Camera::GetForward() const
{
    return forward;
}

DirectX::SimpleMath::Vector3 Camera::GetPosition() const
{
    return position;
}

DirectX::SimpleMath::Vector3 Camera::GetRight() const
{
    DirectX::SimpleMath::Vector3 right;

    right.x = cosf(yaw);
    right.y = 0.0f;
    right.z = -sinf(yaw);

    right.Normalize();

    return right;
}

DirectX::XMMATRIX Camera::GetProjectionMatrixFov(float aspect, float fovDegrees) const
{
    // fovDegrees は縦の視野。16:9 より横に長い画面（21:9 や、最大化したウィンドウ）では、そのままだと
    // 横が 16:9 より広く見えて有利になる。横の視野が 16:9 と同じになるよう、縦を狭める
    constexpr float BASE_ASPECT = 16.0f / 9.0f;
    float fovY = DirectX::XMConvertToRadians(fovDegrees);
    if (aspect > BASE_ASPECT)
        fovY = 2.0f * atanf(tanf(fovY * 0.5f) * BASE_ASPECT / aspect);
    return DirectX::XMMatrixPerspectiveFovLH(fovY, aspect, 0.1f, 100.0f);
}

void Camera::SetLook(float yawRadians, float pitchRadians)
{
    yaw = yawRadians;
    pitch = pitchRadians;
    // 向きを今すぐ反映する。Update の後に呼ぶ観戦では、こうしないと同じフレームの
    // GetForward（聞き手の向き・銃口の位置）が古い向きのままになる（step4b）
    forward.x = cosf(pitch) * sinf(yaw);
    forward.y = sinf(pitch);
    forward.z = cosf(pitch) * cosf(yaw);
}

DirectX::XMMATRIX Camera::GetProjectionMatrix(float aspect) const
{
    return GetProjectionMatrixFov(aspect, GameSettings::Get().fovDegrees);
}

void Camera::SetPosition(const DirectX::SimpleMath::Vector3& pos)
{
    position = pos;
}
