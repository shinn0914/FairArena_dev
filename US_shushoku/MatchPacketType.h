#pragma once
#include <cstdint>

enum class MatchPacketType :uint8_t
{
	JoinQueue,
	MatchFound,
};
