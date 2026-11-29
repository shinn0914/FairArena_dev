#pragma once
#include <cstdint>
#include <memory>
#include <string>

/**
 * @file PlayerApiClient.h
 * @brief ランクサーバーのプレイヤーの API（/api/…）へ頼む係（B2b）。
 *        WinHTTP の呼び出しは別のスレッド1本で順番に行い、描画を止めない。返事はキューに入れ、メインの更新で Poll で取り出す。
 *        EC2 へは https://<住所>/api（443番。証明書の確認は外さない）、手元（127.x）へは http://127.0.0.1:8080/api。
 *        プロキシは中継（RelayBridge.h）と同じく Windows の設定に従い、その道で届かなければプロキシを通さずにも試す。
 *        送り直すのは「サーバーに届いていない」と分かる失敗のときだけ（時間切れは、届いたかもしれないので送り直さない）。
 */
class PlayerApiClient
{
public:
    static constexpr int LOCAL_PORT = 8080;   ///< 手元のランクサーバー（RankServer の --port の既定）

    struct Response
    {
        uint32_t id = 0;              ///< Send が返した番号
        int status = 0;               ///< HTTP の状態。届かなかったときは 0
        std::string body;             ///< 返事の本文（JSON。nginx の 429 などは HTML）
        unsigned long winError = 0;   ///< status が 0 のときの WinHTTP の番号
        unsigned long certFlags = 0;  ///< 証明書の確認で落ちたときの旗（WINHTTP_CALLBACK_STATUS_FLAG_*）
    };

    static PlayerApiClient& Get();

    /// @brief 手元のランクサーバーか（127.x・localhost）。手元は HTTP で、プロキシを通さない
    static bool IsLocal(const std::string& serverIp) { return serverIp.rfind("127.", 0) == 0 || serverIp == "localhost"; }

    /// @brief 宛先を決めて係のスレッドを動かす。起動時に1度
    void Start(const std::string& serverIp);
    /// @brief 頼む。すぐ戻り、番号を返す（返事は Poll で同じ番号が来る）。動いていなければ 0
    uint32_t Send(const std::string& method, const std::string& path, const std::string& jsonBody, const std::string& token);
    /// @brief 届いた返事を1つ取り出す。無ければ false
    bool Poll(Response& out);
    /// @brief 止める（終了時）。途中の WinHTTP の呼び出しは待たない
    void Stop();

private:
    struct Core;
    std::shared_ptr<Core> core;
};
