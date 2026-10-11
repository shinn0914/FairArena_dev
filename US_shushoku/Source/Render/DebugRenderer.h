#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include<vector>
#include<DirectXMath.h>
#include<wrl/client.h>

#include"Collision/Collision.h"


#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

class Graphics;
class Camera;

class DebugRenderer
{
public:
	static void DrawLine(
		const DirectX::XMFLOAT3& start,
		const DirectX::XMFLOAT3& end);

	static void DrawAABB(const Collision::AABB& aabb);
	static void Render(Graphics& graphics,Camera& camera);

	static inline bool enabled = false;   ///< 当たり判定ワイヤーの表示（既定OFF）
private:
	struct Line
	{
		DirectX::XMFLOAT3 start;
		DirectX::XMFLOAT3 end;
	};

	static inline std::vector<Line> lines;
};

