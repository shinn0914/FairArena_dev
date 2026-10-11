#pragma once
#include <cstdint>
#include<string>
#include<winsock2.h>
/**
 * @class ServerDiscovery
 * @brief UDP ブロードキャストを受信してマッチメイキングサーバーの IP を自動検出するクラス。
 */
class ServerDiscovery
{
public:
    /**
     * @brief ブロードキャストを待ち受けてサーバー IP を返す。
     * @param timeoutSec タイムアウト秒数
     * @return 発見したサーバーの IP 文字列。見つからなければ "127.0.0.1"
     */
    static std::string Discover(int timeoutSec = 5);

    /** @brief ブロードキャスト受信に使うポート番号 */
    static constexpr uint16_t BROADCAST_PORT = 7779;

    /** @brief サーバーが送信する識別文字列 */
    static constexpr const char* BROADCAST_MSG = "MATCH_SERVER";
};

