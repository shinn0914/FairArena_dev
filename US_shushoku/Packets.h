#pragma once
#include"PacketType.h"
#pragma pack(push,1)

struct PlayerStatePacket
{
    PacketType type = PacketType::PlayerState;
    float x, y, z;
    float velX, velY, velZ;
};

struct ShootEventPacket
{
    PacketType type = PacketType::ShootEvent;
    float originX, originY, originZ;
    float dirX, dirY, dirZ;
    float speed;
};

struct DamageEventPacket
{
    PacketType type = PacketType::DamageEvent;
    int damage;
    bool isHeadshot;
};

struct DeadEventPacket
{
    PacketType type = PacketType::DeadEvent;
};

struct GameStartPacket
{
    PacketType type = PacketType::GameStart;
};

struct GameEndPacket
{
    PacketType type = PacketType::GameEnd;
    bool hostWin;  // true = ホスト勝利, false = クライアント勝利
};

#pragma pack(pop)

