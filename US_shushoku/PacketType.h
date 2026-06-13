#pragma once
#include <cstdint>

enum class PacketType :uint8_t
{
	PlayerState,	//毎フレーム：位置、速度
	ShootEvent,		//射撃イベント
	DamageEvent,	//ダメージ通知
	DeadEvent,		//死亡通知
	GameStart,		//ゲーム開始
	GameEnd,		//ゲーム終了
};
