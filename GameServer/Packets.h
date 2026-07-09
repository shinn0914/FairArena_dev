#pragma once
#include<cstdint>

#pragma pack(push,1)

enum class PacketType :uint8_t
{
	GameStart	= 1,
	PlayerInput	= 2,
	ShootInput	= 3,
	GameState	= 4,
	HitResult	= 5,
	GameEnd		= 6,
	RoundEnd	= 7,
};

struct GameStartPacket
{
	PacketType type = PacketType::GameStart;
	uint8_t playerID;	//0 or 1
};

struct PlayerInputPacket
{
	PacketType type = PacketType::PlayerInput;
	float x, y, z;
	float velX, velY, velZ;
};

struct ShootInputPacket
{
	PacketType type = PacketType::ShootInput;
	float originX, originY, originZ;
	float dirX, dirY, dirZ;
	float speed;
};

struct GameStatePacket
{
	PacketType type = PacketType::GameState;
	float p0x, p0y, p0z;
	float p1x, p1y, p1z;
	int p0hp, p1hp;
};

struct HitResultPacket
{
	PacketType type = PacketType::HitResult;
	uint8_t targetID;
	int     damage;
	bool    isHeadshot;
	int     remainingHP;
};

struct GameEndPacket
{
	PacketType type = PacketType::GameEnd;
	uint8_t winnerID;
};

struct RoundEndPacket {
	PacketType type = PacketType::RoundEnd;
	uint8_t roundWinnerID;
	uint8_t p0Rounds;
	uint8_t p1Rounds;
};

#pragma pack(pop)