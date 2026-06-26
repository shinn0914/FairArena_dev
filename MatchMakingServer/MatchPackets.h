#pragma once
#include"MatchPacketType.h"

#pragma pack(push,1)

struct JoinQueuePacket
{
	MatchPacketType type =
		MatchPacketType::JoinQueue;
	uint16_t port;
};

struct MatchFoundPacket
{
	MatchPacketType type =
		MatchPacketType::MatchFound;
	char opponentIp[64];
	uint16_t opponentPort;
	bool isHost;
};

#pragma pack(pop)