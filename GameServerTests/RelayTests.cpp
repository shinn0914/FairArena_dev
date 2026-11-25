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

    void RunRateBucket(Result& r)
    {
        // 試合と同じ毎秒 60 件を 60 秒続けても、1件も捨てない
        Relay::RateBucket steady(Relay::RATE_MSGS_PER_SEC, Relay::BURST_MSGS);
        bool allPassed = true;
        for (int i = 0; i < 60 * 60; ++i)
        {
            steady.Refill(i / 60.0);
            if (!steady.CanSpend(1.0)) allPassed = false;
            else steady.Spend(1.0);
        }
        Check(r, allPassed, "N2b: 毎秒 60 件を続けても捨てない");

        // 回線が 7.5 秒止まった後、たまった 7.5 秒ぶん（毎秒 60 件）と ENet の送り直しが一度に届いても通す
        Relay::RateBucket stall(Relay::RATE_MSGS_PER_SEC, Relay::BURST_MSGS);
        for (int i = 0; i < 600; ++i) { stall.Refill(i / 60.0); stall.Spend(1.0); }   // 10 秒ふつうに遊ぶ
        stall.Refill(10.0 + 7.5);
        int passed = 0;
        for (int i = 0; i < 600; ++i)
            if (stall.CanSpend(1.0)) { stall.Spend(1.0); ++passed; }
        Check(r, passed == 600, "N2b: 7.5 秒止まった後の吐き出し（600 件）を捨てない");

        // 上限を超えて送り続けるものは、ためた分を使い切ったあと、平均の上限までしか通さない
        Relay::RateBucket flood(Relay::RATE_MSGS_PER_SEC, Relay::BURST_MSGS);
        int floodPassed = 0;
        for (int i = 0; i < 1000 * 10; ++i)   // 毎秒 1000 件を 10 秒
        {
            flood.Refill(i / 1000.0);
            if (flood.CanSpend(1.0)) { flood.Spend(1.0); ++floodPassed; }
        }
        Check(r, floodPassed <= (int)(Relay::BURST_MSGS + Relay::RATE_MSGS_PER_SEC * 10) + 1,
            "N2b: 送り続けると、ためた分＋毎秒の上限までしか通さない");
        Check(r, floodPassed >= (int)(Relay::BURST_MSGS + Relay::RATE_MSGS_PER_SEC * 9.9),
            "N2b: 送り続けても、毎秒の上限の分はちゃんと通す");

        // 長く何も来なくても、ためられるのは burst まで。時計が戻っても増えない
        Relay::RateBucket idle(Relay::RATE_MSGS_PER_SEC, Relay::BURST_MSGS);
        idle.Refill(0.0);
        idle.Refill(1000.0);
        Check(r, idle.tokens == Relay::BURST_MSGS, "N2b: 長く空いても burst より多くはためない");
        idle.Spend(10.0);
        idle.Refill(999.0);
        Check(r, idle.tokens == Relay::BURST_MSGS - 10.0, "N2b: 前の時刻を渡されても増えない");

        // 量の上限も同じ形（大きいメッセージは、その大きさぶん使う）
        Relay::RateBucket bytes(Relay::RATE_BYTES_PER_SEC, Relay::BURST_BYTES);
        bytes.Refill(0.0);
        int big = 0;
        while (bytes.CanSpend((double)Relay::MAX_DATAGRAM)) { bytes.Spend((double)Relay::MAX_DATAGRAM); ++big; }
        Check(r, big == (int)(Relay::BURST_BYTES / Relay::MAX_DATAGRAM), "N2b: 量の上限は大きさで数える");
    }

    /// @brief 中継の開き直しの間隔（N3）
    void RunReopen(Result& r)
    {
        Check(r, Relay::CanReopen(10000, 0), "N3: 開いてから5秒たっていれば、頼まれたら開き直す");
        Check(r, !Relay::CanReopen(10000, 6000), "N3: 開いてから5秒たつまでは開き直さない（開き直しは5秒に1回まで）");
        Check(r, Relay::CanReopen(11000, 6000), "N3: 5秒たてば、また開き直せる");

        Check(r, !Relay::ShouldReopen(true, false, false, 999.0), "A3: 引っ越しを始めて1秒たつまでは開き直さない（TCP が送り直して戻るのを待つ）");
        Check(r, Relay::ShouldReopen(true, false, false, 1000.0), "A3: 引っ越しを始めて1秒（止まって2秒）たっても戻らなければ開き直す");
        Check(r, !Relay::ShouldReopen(true, false, true, 1500.0), "A3: 1つの止まりで開き直すのは1回だけ");
        Check(r, !Relay::ShouldReopen(true, true, false, 1500.0), "A3: 頼まれて始めた引っ越し（開き直した・ネットワークが変わった）では開き直さない");
        Check(r, !Relay::ShouldReopen(false, false, false, 1500.0), "A3: 引っ越していなければ開き直さない");
    }

    void Run(Result& r)
    {
        RunFrame(r);
        RunPorts(r);
        RunSubprotocol(r);
        RunRateBucket(r);
        RunReopen(r);
    }
}

void RunRelayTests(Test::Result& r)
{
    RelayTest::Run(r);
}