/**
 * @file RelayRoute.cpp
 * @brief RelayRoute の実装。中継の橋は1つだけ持ち、ロビーとゲームサーバーで使い回す。
 */
#include "Network/RelayRoute.h"
#include "Net/RelayBridge.h"
#include "Net/SecureEnet.h"   // IsLoopbackHost
#include "App/Debug.h"
#include <memory>

namespace
{
    bool g_forceRelay = false;     ///< --force-relay
    bool g_alwaysRelay = false;    ///< 設定画面の「通信の経路：いつも中継」
    bool g_lobbyRelay = false;     ///< ロビーへ UDP がつながらず、中継へ切り替えた（試合も中継）
    bool g_gameRelay = false;      ///< ゲームサーバーへ UDP がつながらず、試合だけ中継へ切り替えた
    bool g_blockLobby = false;     ///< 試験用：ロビーへの直接の UDP を届かなくする
    bool g_blockGame = false;      ///< 試験用：ゲームサーバーへの直接の UDP を届かなくする
    std::string g_proxy;
    std::unique_ptr<Relay::Bridge> g_bridge;
    std::string g_bridgeHost;      ///< 橋がつないでいる中継の入口
    constexpr uint16_t LOBBY_PORT = 7778;   ///< MatchmakingScene::MATCH_PORT と同じ
    constexpr uint16_t BLOCKED_PORT = 9;    ///< 試験用の届かない先（サーバーで開いていないポート）
}

void RelayRoute::Configure(bool forceRelay, const std::string& proxy)
{
    g_forceRelay = forceRelay;
    g_proxy = proxy;
    if (forceRelay)
        Debug::Log("[Relay] いつも中継を使います（" + (proxy.empty() ? std::string("プロキシは Windows の設定") : "プロキシ " + proxy) + "）");
}

void RelayRoute::SetAlwaysRelay(bool always)
{
    g_alwaysRelay = always;
}

bool RelayRoute::AlwaysRelay()
{
    return g_forceRelay || g_alwaysRelay;
}

bool RelayRoute::UseRelay(Target target)
{
    if (AlwaysRelay() || g_lobbyRelay) return true;
    return target == Target::Game && g_gameRelay;
}

void RelayRoute::SwitchToRelay(Target target)
{
    if (target == Target::Lobby) g_lobbyRelay = true;
    else g_gameRelay = true;
    Debug::Log(target == Target::Lobby ? "[Relay] ロビーへ UDP がつながらないため、中継へ切り替えます"
        : "[Relay] ゲームサーバーへ UDP がつながらないため、試合を中継へ切り替えます");
}

bool RelayRoute::Switched()
{
    return g_lobbyRelay || g_gameRelay;
}

std::string RelayRoute::LastError()
{
    return g_bridge ? g_bridge->LastError() : std::string();
}

const std::string& RelayRoute::ProxyOption()
{
    return g_proxy;
}

bool RelayRoute::Resolve(const std::string& host, uint16_t port, ENetAddress& out, bool& trustDevKey)
{
    ENetAddress real{};
    if (enet_address_set_host(&real, host.c_str()) != 0)
    {
        Debug::Log("[Relay] サーバーの住所を引けません: " + host);
        return false;
    }
    real.port = port;
    trustDevKey = IsLoopbackHost(real.host);
    const Target target = (port == LOBBY_PORT) ? Target::Lobby : Target::Game;
    if (!UseRelay(target))
    {
        out = real;
        // 試験用：直接の UDP が届かない回線のまね（中継へ切り替わるのを確かめる）
        if (target == Target::Lobby ? g_blockLobby : g_blockGame) out.port = BLOCKED_PORT;
        return true;
    }

    // 中継の入口が変わったら（開発用と本番を切り替えたときなど）、橋を作り直す
    if (!g_bridge || g_bridgeHost != host)
    {
        g_bridge = std::make_unique<Relay::Bridge>();
        Relay::Bridge::Options o;
        o.host = host;
        o.proxy = g_proxy;
        o.log = [](const std::string& s) { Debug::Log(s); };
        g_bridge->Start(o);
        g_bridgeHost = host;
    }
    // 開くのは待たない。開くまでの間に ENet が送ったものは、橋がためておいて開いたら送る
    const uint16_t local = g_bridge->LocalPortFor(port);
    if (local == 0)
    {
        Debug::Log("[Relay] 中継の橋の口を開けません");
        return false;
    }
    out = ENetAddress{};
    enet_address_set_host(&out, "127.0.0.1");
    out.port = local;
    return true;
}

void RelayRoute::SetTestBlockUdp(const std::string& which)
{
    g_blockLobby = (which == "lobby" || which == "all");
    g_blockGame = (which == "game" || which == "all");
    Debug::Log("[Relay] 試験：直接の UDP を届かなくします（" + which + "）");
}

void RelayRoute::Shutdown()
{
    g_bridge.reset();
}

uint32_t RelayRoute::BridgeOpenCount()
{
    return g_bridge ? g_bridge->OpenCount() : 0;
}

void RelayRoute::ReopenBridgeForGame()
{
    if (g_bridge && UseRelay(Target::Game)) g_bridge->Reopen();
}