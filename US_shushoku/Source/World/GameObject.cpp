#include "World/GameObject.h"
#include"World/Camera.h"

void GameObject::Update(float deltaTime)
{
}

void GameObject::Draw(Graphics& graphics,Camera& camera)
{
}

void GameObject::SetPosition(
    float x,
    float y,
    float z)
{
    position.x = x;
    position.y = y;
    position.z = z;
}

DirectX::XMFLOAT3
GameObject::GetPosition() const
{
    return position;
}