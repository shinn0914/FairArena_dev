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
    bool g_forceRelay = false;
    std::string g_proxy;
    std::unique_ptr<Relay::Bridge> g_bridge;
    std::string g_bridgeHost;   ///< 橋がつないでいる中継の入口
    constexpr int OPEN_WAIT_MS = 5000;
}

void RelayRoute::Configure(bool forceRelay, const std::string& proxy)
{
    g_forceRelay = forceRelay;
    g_proxy = proxy;
    if (forceRelay)
        Debug::Log("[Relay] いつも中継を使います（" + (proxy.empty() ? std::string("プロキシは Windows の設定") : "プロキシ " + proxy) + "）");
}

bool RelayRoute::UseRelay()
{
    return g_forceRelay;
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
    if (!UseRelay())
    {
        out = real;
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
    if (!g_bridge->WaitOpen(OPEN_WAIT_MS))
    {
        Debug::Log("[Relay] 中継が開きません: " + g_bridge->LastError());
        return false;
    }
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

void RelayRoute::Shutdown()
{
    g_bridge.reset();
}