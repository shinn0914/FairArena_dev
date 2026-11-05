#include "Net/RelayFrame.h"
#include "TestCheck.h"
#include <string>

/**
 * @file RelayTests.cpp
 * @brief 443番の中継（N2b）の自己試験。WebSocket の1メッセージの形、中継してよい宛先、副プロトコルの見分けを確かめる。
 */
namespace RelayTest
{
    using Test::Result;
    using Test::Check;

    void RunFrame(Result& r)
    {
        const std::string msg = Relay::Pack(7801, "abc", 3);
        Check(r, msg.size() == 5 && (uint8_t)msg[0] == 0x1E && (uint8_t)msg[1] == 0x79 && msg.compare(2, 3, "abc") == 0,
            "N2b: ポート（大きい桁が先）と中身を1メッセージにできる");

        uint16_t port = 0;
        const char* data = nullptr;
        size_t size = 0;
        Check(r, Relay::Unpack(msg, port, data, size) && port == 7801 && size == 3 && std::string(data, size) == "abc",
            "N2b: 1メッセージからポートと中身を取り出せる");

        Check(r, !Relay::Unpack(std::string(), port, data, size), "N2b: 空のメッセージは読まない");
        Check(r, !Relay::Unpack(Relay::Pack(7778, nullptr, 0), port, data, size), "N2b: 中身の無いメッセージは読まない");

        const std::string full(Relay::MAX_DATAGRAM, 'x');
        Check(r, Relay::Unpack(Relay::Pack(7778, full.data(), full.size()), port, data, size) && size == Relay::MAX_DATAGRAM,
            "N2b: いちばん大きい中身（1400B）は読める");
        const std::string over(Relay::MAX_DATAGRAM + 1, 'x');
        Check(r, !Relay::Unpack(Relay::Pack(7778, over.data(), over.size()), port, data, size), "N2b: 大きすぎる中身は読まない");
        Check(r, Relay::MAX_DATAGRAM >= 1392, "N2b: ENet の既定の MTU（1392）のパケットが入る");
    }

    void RunPorts(Result& r)
    {
        Check(r, Relay::IsAllowedPort(7778), "N2b: ロビー（7778）へは中継する");
        Check(r, Relay::IsAllowedPort(7800) && Relay::IsAllowedPort(7805), "N2b: ゲームサーバー（7800〜7805）へは中継する");
        Check(r, !Relay::IsAllowedPort(7799) && !Relay::IsAllowedPort(7806), "N2b: ゲームサーバーの範囲の外へは中継しない");
        Check(r, !Relay::IsAllowedPort(7790) && !Relay::IsAllowedPort(7780) && !Relay::IsAllowedPort(Relay::LOCAL_PORT),
            "N2b: マッチメイカー・古い口・中継自身へは中継しない");
        Check(r, !Relay::IsAllowedPort(3478) && !Relay::IsAllowedPort(22) && !Relay::IsAllowedPort(0),
            "N2b: STUN・SSH・0 へは中継しない");
    }

    void RunSubprotocol(Result& r)
    {
        Check(r, Relay::OffersSubprotocol("fairarena-relay-1"), "N2b: 副プロトコルが1つだけでも見つける");
        Check(r, Relay::OffersSubprotocol("chat, fairarena-relay-1") && Relay::OffersSubprotocol(" fairarena-relay-1 ,x"),
            "N2b: 並んだ中からも、前後の空白があっても見つける");
        Check(r, !Relay::OffersSubprotocol("") && !Relay::OffersSubprotocol("fairarena-relay"), "N2b: 無いときは無いと言う");
        Check(r, !Relay::OffersSubprotocol("fairarena-relay-10") && !Relay::OffersSubprotocol("xfairarena-relay-1"),
            "N2b: 名前の一部だけが合うものは別の版として扱う");
    }

    void Run(Result& r)
    {
        RunFrame(r);
        RunPorts(r);
        RunSubprotocol(r);
    }
}

void RunRelayTests(Test::Result& r)
{
    RelayTest::Run(r);
}