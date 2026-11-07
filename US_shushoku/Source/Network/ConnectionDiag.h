/**
 * @file ConnectionDiag.h
 * @brief 接続診断（N1）。別のスレッドで、ロビー・ゲームサーバー・STUN に問い合わせて回線の様子を調べる。
 *        調べる順番：ロビー（UDP 7778）→ ゲームサーバー（UDP 7800〜7803）→ STUN（3478・3479）
 *        → 数秒あけてもう一度 STUN（3478）→ Windows のプロキシの設定 → 443番の中継（N2b。実際に開いて、
 *        中継を通してロビーに問い合わせる）。
 *        UDP の問い合わせは全部、同じ手元のポートから送る（宛先によって外向きの住所が変わるかを比べるため）。
 *        画面（DiagScene）は Snapshot() で途中経過を毎フレーム読む。
 */
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "Net/Diag.h"

class ConnectionDiag
{
public:
    /// @brief 1つの項目の状態
    enum class State : uint8_t { Waiting, Running, Ok, Failed, Skipped };

    /// @brief 1つの問い合わせの結果
    struct Probe
    {
        State        state = State::Waiting;
        int          attempt = 0;        ///< 何回目の問い合わせで返事が来たか（1〜3）
        int          rttMs = 0;          ///< 往復の時間
        DiagEndpoint seen;               ///< 返事に入っていた、外から見えた手元の住所
        uint16_t     serverPort = 0;     ///< 答えたサーバーのポート（ゲームサーバーは 7800〜7803 のどれか）
        uint16_t     serverVersion = 0;  ///< 答えたサーバーの通信の版（ロビーとゲームサーバーだけ）
    };

    /// @brief Windows のプロキシの設定
    enum class Proxy : uint8_t
    {
        Unknown,    ///< まだ調べていない・読めなかった
        None,       ///< 使わない
        Manual,     ///< 手で決めたプロキシがある
        Auto,       ///< 自動検出（WPAD）か自動設定（PAC）で、プロキシが見つかった
    };

    /// @brief 中継の WebSocket が通った道（並びは Relay::Bridge::Route と同じ）
    enum class RelayPath : uint8_t { None, WindowsSettings, Direct, NamedProxy };

    /// @brief 調べた結果の全部
    struct Report
    {
        Probe        lobby, game, stunA, stunB, stunLater;
        DiagEndpoint local;              ///< 手元の住所
        State        proxyState = State::Waiting;
        Proxy        proxy = Proxy::Unknown;
        std::string  proxyServer;        ///< プロキシの住所（ASCII）
        Probe        relay;              ///< 443番の中継を通したロビーへの問い合わせ（N2b）
        RelayPath    relayPath = RelayPath::None;   ///< 中継が開いた道（開かなければ None）
        std::string  relayError;         ///< 中継を開けなかった理由（Net/RelayBridge.h の言葉）
        bool         resolveFailed = false;   ///< サーバーの名前が引けなかった
        bool         done = false;
    };

    static constexpr uint16_t LOBBY_PORT = 7778;
    static constexpr uint16_t GAME_PORT_FIRST = 7800;
    static constexpr uint16_t GAME_PORT_LAST = 7803;
    static constexpr uint16_t STUN_PORT_A = 3478;
    static constexpr uint16_t STUN_PORT_B = 3479;

    ConnectionDiag() = default;
    /// @brief 調べている途中なら止めるよう伝え、待たずに抜ける（プロキシの自動検出は数秒かかることがある）
    ~ConnectionDiag();
    ConnectionDiag(const ConnectionDiag&) = delete;
    ConnectionDiag& operator=(const ConnectionDiag&) = delete;

    /// @brief 調べ始める（1回だけ）
    void Start(const std::string& serverHost);
    /// @brief 今の途中経過
    Report Snapshot() const;

private:
    /// @brief スレッドと画面が両方から触るもの。スレッドが自分の分を持つので、画面が先に消えても安全
    struct Shared
    {
        std::mutex        mutex;
        Report            report;
        std::atomic<bool> cancel{ false };
    };
    std::shared_ptr<Shared> shared = std::make_shared<Shared>();
    std::thread worker;

    static void Run(std::shared_ptr<Shared> s, std::string serverHost);
};