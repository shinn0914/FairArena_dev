/**
 * @file UiText.h
 * @brief 画面に出す文字列をまとめた場所。日本語はここにしか書かない。
 *
 * ここを変えたら tools/make_hud_font.ps1 を実行して hud.spritefont を作り直すこと。
 * フォントに無い文字は '?' で描かれ、Debug Console に [Font] missing glyph と出る。
 * ソースは /utf-8 でビルドしているので、日本語も普通の "..." のまま UTF-8 になる。
 * ログ（Debug::Log）には使わない。ログは後から検索しやすいよう英語のまま。
 */
#pragma once
#include <string>

namespace UiText
{
    // --- タイトル ---
    constexpr const char* GAME_TITLE = "1VS1 ARENA";
    constexpr const char* TITLE_RULE = "5ラウンド先取で勝利";   // サーバーの MAX_ROUNDS を変えたらここも直す
    constexpr const char* TITLE_START = "クリックまたは Enter でスタート";

    // --- 操作方法（タイトルとマッチング中のパネル）。キーの名前は刻印に合わせて英字 ---
    constexpr const char* CONTROLS = "操作方法";
    constexpr const char* KEY_MOVE = "W A S D";
    constexpr const char* KEY_AIM = "マウス";
    constexpr const char* KEY_SHOOT = "左クリック";
    constexpr const char* KEY_RELOAD = "R";
    constexpr const char* KEY_JUMP = "SPACE";
    constexpr const char* KEY_OPTIONS = "ESC";
    constexpr const char* ACT_MOVE = "移動";
    constexpr const char* ACT_AIM = "視点";
    constexpr const char* ACT_SHOOT = "射撃";
    constexpr const char* ACT_RELOAD = "リロード";
    constexpr const char* ACT_JUMP = "ジャンプ";
    constexpr const char* ACT_OPTIONS = "オプション";

    // --- マッチング ---
    constexpr const char* SEARCHING = "対戦相手を探しています";   // 後ろに . を0〜3個付けて動かす
    constexpr const char* SEARCH_CANCEL = "ESC でキャンセル";
    constexpr const char* MATCH_FOUND = "対戦相手が見つかりました";
    constexpr const char* NO_OPPONENT = "対戦相手が見つかりませんでした";
    constexpr const char* SERVER_UNREACHABLE = "サーバーに接続できませんでした";
    constexpr const char* RETURNING_TO_TITLE = "タイトルに戻ります";

    // --- 試合中 ---
    constexpr const char* WAITING_OPPONENT = "対戦相手を待っています...";
    constexpr const char* RECONNECTING = "再接続しています...";
    constexpr const char* OPPONENT_DISCONNECTED = "対戦相手の接続が切れました";
    constexpr const char* ELIMINATED = "ELIMINATED";
    inline std::string NextRound(int sec) { return "NEXT " + std::to_string(sec); }
    inline std::string DrawNextRound(int sec) { return "DRAW - NEXT " + std::to_string(sec); }

    // --- オプション ---
    constexpr const char* OPTIONS = "オプション";
    constexpr const char* OPTIONS_CLOSE = "ESC で閉じる";
    constexpr const char* OPT_SENSITIVITY = "マウス感度";
    constexpr const char* OPT_VOLUME = "音量";
    constexpr const char* OPT_FOV = "視野角";

    // --- 結果 ---
    constexpr const char* RESULT_VICTORY = "VICTORY";
    constexpr const char* RESULT_DEFEAT = "DEFEAT";
    constexpr const char* RESULT_DRAW = "DRAW";
    constexpr const char* RESULT_CONNECTION_LOST = "接続が切れました";
    constexpr const char* RESULT_CANCELLED = "試合中止";
    inline std::string BackToTitleIn(int sec) { return std::to_string(sec) + " 秒後にタイトルへ戻ります"; }
    constexpr const char* RESULT_CONFIRM = "クリックまたは Enter でタイトルへ";
}
