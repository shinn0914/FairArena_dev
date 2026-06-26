#pragma once

// winsock2 を windows.h より必ず先にインクルード
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>

#include <enet/enet.h>
#include <functional>
#include "Packets.h"
enum class NetworkRole
{
	None,
	Host,
	Client
};

class NetworkManager
{
public:
	~NetworkManager();

	bool StartHost(uint16_t port = 7777);
	bool ConnectToHost(const char* ip, uint16_t port = 7777);

	void Disconnect();

	void Update();

    void SendPlayerState(float x, float y, float z,
        float velX, float velY, float velZ);
    void SendShootEvent(float ox, float oy, float oz,
        float dx, float dy, float dz, float speed);
    void SendDamageEvent(int damage, bool isHeadshot);
    void SendDeadEvent();
    void SendGameStart();
    void SendGameEnd(bool hostWin);

    /// @brief マッチメイキング用の ENetHost を作成して返す。
    ENetHost* CreateMatchmakingHost();

    /// @brief CreateMatchmakingHost で作成したホストを破棄する。
    void DestroyMatchmakingHost();

    bool IsConnected() const;
    NetworkRole GetRole() const { return role; }

    // コールバック  GameScene 側でセットする
    std::function<void(const PlayerStatePacket&)>  onPlayerState;
    std::function<void(const ShootEventPacket&)>   onShootEvent;
    std::function<void(const DamageEventPacket&)>  onDamageEvent;
    std::function<void()>                          onDeadEvent;
    std::function<void()>                          onGameStart;
    std::function<void(bool)>                      onGameEnd;
    std::function<void()>                          onPeerConnected;
    std::function<void()>                          onPeerDisconnected;

private:
    void SendRaw(const void* data, size_t size, bool reliable = true);
    void DispatchPacket(const uint8_t* data, size_t size);

    ENetHost* host = nullptr;
    ENetHost* matchHost = nullptr;///< マッチメイキング用の一時ホスト
    ENetPeer* peer = nullptr;
    NetworkRole role = NetworkRole::None;
    bool connected = false;
};

