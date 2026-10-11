#include "Network/ServerDiscovery.h"
#include<WS2tcpip.h>
#include<string>

#pragma comment(lib,"ws2_32.lib")

std::string ServerDiscovery::Discover(int timeoutSec)
{
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    BOOL broadcast = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (char*)&broadcast, sizeof(broadcast));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(BROADCAST_PORT);
    addr.sin_addr.s_addr = INADDR_ANY;
    bind(sock, (sockaddr*)&addr, sizeof(addr));

    //タイムアウト設定
    DWORD timeout = timeoutSec * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (char*)&timeout, sizeof(timeout));

    char buf[64]{};
    sockaddr_in sender{};
    int senderLen = sizeof(sender);

    int received = recvfrom(sock, buf, sizeof(buf) - 1, 0, (sockaddr*)&sender, &senderLen);

    std::string result = "127.0.0.1";

    if (received > 0 && strcmp(buf, BROADCAST_MSG) == 0)
    {
        char ip[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &sender.sin_addr, ip, sizeof(ip));
        result = ip;
    }

    closesocket(sock);
    WSACleanup();
    return result;
}
