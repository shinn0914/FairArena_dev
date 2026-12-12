#pragma once
#include "DbWorker.h"
#include <cstdint>
#include <string>

namespace httplib { class Server; struct Request; struct Response; }
class LiveStore;
class MatchStore;
struct SignKeyPair;   // Net/SecureChannel.h（参加券の署名の鍵、B2c）

/**
 * @file HttpApi.h
 * @brief 管理ページの API（/admin/api/v1/…）の道を受け口に登録する。
 *
 *        画面（ブラウザ）は、ここの API を読んで描くだけ。専用の道具も同じ API を読む（A-1a）。
 *        返事は JSON。時刻は UNIX ミリ秒。全部の返事に Cache-Control: no-store を付ける。
 *
 *        守り（設計書 9節）：/admin の下は全部、まず機器の証明書（nginx が渡す指紋）が登録済みかを見る。
 *        /health と /login のほかの API は、さらにログインの Cookie か、専用の道具のトークンが要る。
 */
namespace HttpApi
{
    /// @brief 道が使うもの
    struct Context
    {
        DbReader* reader = nullptr;   ///< 読み取り専用の接続（スレッドごと）
        DbWorker* worker = nullptr;   ///< 書き込み（DB 係）
        int64_t     startedMs = 0;      ///< ランクサーバーが起動した時刻
        std::string version;            ///< ランクサーバーの版（ビルドの印）
        std::string webDir;             ///< 管理ページのファイル（index.html など）のフォルダー。空なら出さない
        bool        devNoCert = false;  ///< 手元の開発だけ：機器の証明書を確かめない（nginx が無いため）
        LiveStore* live = nullptr;     ///< 各サーバーと機械の今の数字（MetricsApi が読む） 
        MatchStore* matches = nullptr;  ///< 今の試合（MatchApi が読む。M3）
        const SignKeyPair* ticketKey = nullptr;   ///< 参加券の署名の鍵（PlayerApi が使う。B2c）。nullptr なら参加券を出さない
        std::string replayDir;          ///< リプレイの置き場所（PlayerApi と MatchApi が落とすときに読む。R2b・R4）。空なら落とせない
    };

    /// @brief API の頭
    constexpr const char* PREFIX = "/admin/api/v1";
    /// @brief nginx が、確かめた機器の証明書の指紋（SHA-1 の16進）を入れて渡す頭
    constexpr const char* FINGERPRINT_HEADER = "X-Client-Fingerprint";

    /// @brief 道を登録する。ctx は受け口が止まるまで生きていること
    void Register(httplib::Server& svr, const Context& ctx);

    /// @brief 受け口の守りの設定（大きさ・待ち時間・スレッドの数）
    void Configure(httplib::Server& svr, int threads);

    /// @brief ログインしているか（Cookie か、専用の道具のトークン）。していなければ 401 を返して false
    bool RequireLogin(const Context& ctx, const httplib::Request& req, httplib::Response& res);
}

/// @brief 今の時刻（UNIX ミリ秒）
int64_t NowMs();
