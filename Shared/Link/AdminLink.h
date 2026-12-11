#pragma once
#include "Link/TcpLink.h"   // winsock2.h を先に読む
#include "Link/AdminMessages.h"
#include "Link/ProcStats.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

// 試合の要約がいちばん大きいメッセージ。区切り1つ（TcpLink の上限）に収まること
static_assert(sizeof(AdminMatchSummary) <= TcpLink::MAX_PAYLOAD, "AdminMatchSummary does not fit one TcpLink message");
static_assert(sizeof(AdminMatchLive) <= TcpLink::MAX_PAYLOAD, "AdminMatchLive does not fit one TcpLink message");
static_assert(sizeof(AdminSeatTraffic) <= TcpLink::MAX_PAYLOAD, "AdminSeatTraffic does not fit one TcpLink message");

/**
 * @file AdminLink.h
 * @brief 各サーバーからランクサーバー（127.0.0.1:7791）へ数字を送る係。ヘッダーだけ。
 *
 *        使い方：起動したら Configure、ループの中で毎回 Update、1秒ごとの集計で SendMetrics、
 *        何か起きたら SendEvent、停止の合図で終わるときに SendBye。試合の様子は SendLive、要約とつながりの出来事は SendRecord（版2）。
 *        マッチメイカーの組んだ知らせ・終わりの知らせと、ゲームサーバーの試合の要約は SendAcked（ランクサーバーの返事が来るまで持って送り直す、版5・版6）。 
 *        出来事と記録は、つながっていない間も直近の MAX_QUEUED 件まで持ち、つながったら送る（数字と様子は捨てる）。
 *        つながらない・切れた間は何も送らず、間隔を広げてつなぎ直す（1 → 2 → 4 → 5秒）。
 *        ランクサーバーが止まっていても、呼んだ側のループは止まらない（待たない読み書き）。
 *        ログは、つながった・切れたの変わり目だけ出す（ランクサーバーが無い手元でも、ログがあふれない）。
 */
class AdminLink
{
public:
    /**
     * @brief 名乗りの中身を決める。起動して1回
     * @param tag      ログの頭（"[GameServer]" など）
     * @param build    ビルドした日時。呼ぶ側の .cpp で __DATE__ " " __TIME__ を渡す
     * @param linkPort ランクサーバーのポート。変えるのは試験だけ
     */
    void Configure(const char* tag, ServiceKind kind, uint16_t port, uint16_t clientVersion,
        uint16_t internalVersion, uint32_t buildHash, const char* build,
        uint16_t linkPort = ADMIN_LINK_PORT)
    {
        logTag = tag;
        hello = AdminHello{};
        hello.kind = kind;
        hello.port = port;
        hello.instanceId = std::mt19937_64(std::random_device{}())();
        hello.startedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        hello.clientVersion = clientVersion;
        hello.internalVersion = internalVersion;
        hello.buildHash = buildHash;
        // 長ければ終わりの 0 なしで切る（受け手は長さで読む）。残りは AdminHello{} で 0 になっている
        std::memcpy(hello.build, build, strnlen(build, sizeof(hello.build)));
        connector.SetTarget("127.0.0.1", linkPort);
        configured = true;
    }

    /// @brief 毎ループ呼ぶ。つながったら名乗り、届いた返事（Ack、版5）を読み、返事待ちの知らせを送って、切れたかを見る
    void Update(double nowMs)
    {
        if (!configured) return;
        lastNowMs = nowMs;
        if (connector.Update(nowMs))
        {
            connector.Link().SendMsg((uint8_t)AdminType::Hello, hello, nowMs);
            std::printf("%s 管理の連絡口（ランクサーバー 127.0.0.1:%u）につながりました\n", logTag, (unsigned)connector.Port());
            // 返事待ちの物を先に、全部送り直す（版5）。試合の要約を、溜めていた通信量より先に届ける（版6）
            for (Acked& a : acked)
            {
                connector.Link().Send((uint8_t)a.type, a.data.data(), a.data.size(), nowMs);
                a.sentMs = nowMs;
            }
            // つながっていない間に溜めた出来事と記録を、起きた順に送る
            if (!queued.empty())
            {
                for (const auto& e : queued) connector.Link().Send((uint8_t)e.type, e.data.data(), e.data.size(), nowMs);
                std::printf("%s 溜めていた出来事と記録 %zu 件を送りました\n", logTag, queued.size());
                queued.clear();
            }
            std::fflush(stdout);
            connected = true;
        }
        // ランクサーバーが返すのは、返事待ちの知らせへの Ack だけ（版5）。ほかは読み捨てる
        connector.Link().Poll(nowMs, [this](uint8_t type, const uint8_t* body, size_t size) {
            if ((AdminType)type == AdminType::Ack && size == sizeof(AdminAck)) OnAck(body);
            });
        // 返事待ちの知らせを送る。まだ送っていない物と、送ってから ACK_RESEND_MS 返事が無い物
        if (connector.Link().IsOpen())
            for (Acked& a : acked)
                if (a.sentMs < 0.0 || nowMs - a.sentMs >= ACK_RESEND_MS)
                {
                    connector.Link().Send((uint8_t)a.type, a.data.data(), a.data.size(), nowMs);
                    a.sentMs = nowMs;
                }
        if (connected && !connector.Link().IsOpen())
        {
            std::printf("%s 管理の連絡口が切れました（このサーバーはそのまま動きます）\n", logTag);
            std::fflush(stdout);
            connected = false;
        }
    }

    /// @brief 毎秒の数字を送る。m.proc はここで埋める。つながっていなければ捨てる
    template<class T>
    void SendMetrics(T& m, double nowMs)
    {
        if (!connector.Link().IsOpen()) return;
        const ProcStats::Sample p = ProcStats::Read();
        m.proc.cpuUs = p.cpuUs;
        m.proc.rssBytes = p.rssBytes;
        connector.Link().SendMsg((uint8_t)AdminType::Metrics, m, nowMs);
    }

    /**
     * @brief 出来事を送る。つながっていなければ溜めておき、つながったら送る（溜めすぎたら古い物から捨てる）
     * @param level 0 情報・1 注意・2 警告
     * @param code  種類（英小文字・数字・_、23 文字まで）
     * @param text  文（UTF-8。ADMIN_EVENT_MAX_TEXT バイトを超えたら、文字の切れ目で切る）
     */
    void SendEvent(int level, const char* code, const std::string& text)
    {
        if (!configured) return;
        AdminEventHead head{};
        head.ts = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        head.level = (uint8_t)level;
        std::memcpy(head.code, code, strnlen(code, sizeof(head.code) - 1));
        size_t len = text.size() < ADMIN_EVENT_MAX_TEXT ? text.size() : ADMIN_EVENT_MAX_TEXT;
        while (len > 0 && len < text.size() && ((uint8_t)text[len] & 0xC0) == 0x80) --len;   // UTF-8 の文字の途中で切らない
        std::vector<uint8_t> buf(sizeof(head) + len);
        std::memcpy(buf.data(), &head, sizeof(head));
        if (len > 0) std::memcpy(buf.data() + sizeof(head), text.data(), len);
        SendOrQueue(AdminType::Event, std::move(buf));
    }

    /// @brief 残したい記録（試合の要約・つながりの出来事、版2）を送る。出来事と同じく、つながっていなければ溜める
    template<class T>
    void SendRecord(AdminType type, const T& body)
    {
        if (!configured) return;
        std::vector<uint8_t> buf(sizeof(T));
        std::memcpy(buf.data(), &body, sizeof(T));
        SendOrQueue(type, std::move(buf));
    }

    /// @brief 今の様子（試合の毎秒の様子、版2）を送る。数字と同じく、つながっていなければ捨てる
    template<class T>
    void SendLive(AdminType type, const T& body, double nowMs)
    {
        if (connector.Link().IsOpen()) connector.Link().SendMsg((uint8_t)type, body, nowMs);
    }

    /// @brief つながっていない間に持っておく出来事と記録の数
    static constexpr size_t MAX_QUEUED = 256;

    /**
     * @brief 返事（Ack）が来るまで持って送る（版5、B2c）。マッチメイカーの組んだ知らせと終わりの知らせに使う。
     *        つながっていない間も持ち、つながったら送る。送ってから ACK_RESEND_MS 返事が無ければ送り直す
     *        （ランクサーバーが DB に書けなかったとき）。同じ物が2回届いても、ランクサーバーが1回だけ数える。
     *        MAX_ACKED 件を超えたら古い物から捨てる（ランクサーバーが長く止まっているとき）
     */
    template<class T>
    void SendAcked(AdminType type, uint64_t sessionId, uint16_t port, const T& body)
    {
        if (!configured) return;
        Acked a;
        a.type = type;
        a.sessionId = sessionId;
        a.port = port;
        a.data.resize(sizeof(T));
        std::memcpy(a.data.data(), &body, sizeof(T));
        // つながっていれば今すぐ送る。この後に SendRecord で送る物（要約の後の通信量）より先に届く（版6）
        if (connector.Link().IsOpen())
        {
            connector.Link().Send((uint8_t)a.type, a.data.data(), a.data.size(), lastNowMs);
            a.sentMs = lastNowMs;
        }
        acked.push_back(std::move(a));
        if (acked.size() > MAX_ACKED)
        {
            acked.pop_front();
            std::printf("%s 返事の来ない知らせが %zu 件を超えたので、いちばん古い物を捨てました\n", logTag, MAX_ACKED);
        }
    }

    /// @brief 返事待ちの知らせの数
    size_t AckedCount() const { return acked.size(); }

    /// @brief 返事待ちの知らせを持っておく数
    static constexpr size_t MAX_ACKED = 256;
    /// @brief 返事が無いときに送り直すまで
    static constexpr double ACK_RESEND_MS = 5000.0;

    /// @brief 停止の合図で終わるときに呼ぶ。「落ちた」ではなく「止めた」と分かるように知らせてから切る
    void SendBye(double nowMs)
    {
        if (connector.Link().IsOpen()) connector.Link().Send((uint8_t)AdminType::Bye, nullptr, 0, nowMs);
        connector.Link().Close();
        connected = false;
    }

    /// @brief 待つための生のソケット（WaitReadable に渡すと、切れたことにすぐ気づける。渡さなくてもよい）
    TcpLink::Socket Handle() { return connector.Link().Handle(); }

    bool IsOpen() { return connector.Link().IsOpen(); }

private:
    /// @brief つながっていない間に溜めた1件
    struct Queued
    {
        AdminType type;
        std::vector<uint8_t> data;
    };

    /// @brief 返事待ちの1件（版5）
    struct Acked
    {
        AdminType type;
        uint64_t sessionId = 0;
        uint16_t port = 0;
        std::vector<uint8_t> data;
        double sentMs = -1.0;   ///< 最後に送った時刻。負ならまだ送っていない
    };

    /// @brief 返事が来た知らせを外す
    void OnAck(const uint8_t* body)
    {
        AdminAck ack{};
        std::memcpy(&ack, body, sizeof(ack));
        for (auto it = acked.begin(); it != acked.end(); ++it)
            if ((uint8_t)it->type == ack.type && it->sessionId == ack.sessionId && it->port == ack.port)
            {
                acked.erase(it);
                return;
            }
    }

    /// @brief つながっていれば送り、つながっていなければ溜める（溜めすぎたら古い物から捨てる）
    void SendOrQueue(AdminType type, std::vector<uint8_t> buf)
    {
        if (connector.Link().IsOpen())
        {
            connector.Link().Send((uint8_t)type, buf.data(), buf.size(), 0.0);
            return;
        }
        queued.push_back({ type, std::move(buf) });
        if (queued.size() > MAX_QUEUED) queued.pop_front();
    }

    TcpLink::Connector connector;
    AdminHello  hello{};
    std::deque<Queued> queued;   ///< つながっていない間の出来事と記録
    std::deque<Acked> acked;     ///< 返事待ちの知らせ（版5）
    const char* logTag = "";
    double lastNowMs = 0.0;   ///< 最後に Update に渡された時刻（SendAcked がすぐ送るときに使う）
    bool configured = false;
    bool connected = false;
};
