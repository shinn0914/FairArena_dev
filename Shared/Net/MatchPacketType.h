#pragma once
#include <cstdint>

enum class MatchPacketType :uint8_t
{
	JoinQueue,
	MatchFound,
	Rejected,	///< ロビー → クライアント：並ぶのを断った（版やモードが合わない）。直後に切断する
};
