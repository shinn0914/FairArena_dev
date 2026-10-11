#pragma once
#include"Scene/SceneType.h"

class Graphics;

class Scene
{
public:
	virtual ~Scene() = default;

	virtual void Update(float dt, Graphics& g) = 0;
	virtual void Draw(Graphics& g) = 0;
	virtual bool IsFinished() const = 0;
	
	virtual SceneType GetNextScene() const = 0;

	virtual ResultType GetResultType() const
	{
		return ResultType::Clear;
	}
};
