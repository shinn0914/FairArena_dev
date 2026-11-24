/**
 * @file UiText.h
 * @brief 画面に出す文字列をまとめた場所。日本語はここにしか書かない。
 *
 * ただし中継が開けなかった理由（接続診断に出す）だけは、LoadTestClient と共有する Shared/Net/RelayBridge.h にある。
 * ここか RelayBridge.h を変えたら tools/make_hud_font.ps1 を実行して hud.spritefont を作り直すこと（両方を読む）。
 * フォントに無い文字は '?' で描かれ、Debug Console に [Font] missing glyph と出る。
 * ソースは /utf-8 でビルドしているので、日本語も普通の "..." のまま UTF-8 になる。
 * ログ（Debug::Log）には使わない。ログは後から検索しやすいよう英語のまま。
 */
#pragma once
#include <string>
#include "Net/GameMode.h"
#include "Net/Packets.h"

namespace UiText
{
    // --- タイトル ---
    constexpr const char* GAME_TITLE = "FAIR ARENA";
    constexpr const char* TITLE_START = "クリックまたは Enter でスタート";
    constexpr const char* MODE_HINT = "← → でモードを選ぶ";   // 選べるモードが2つ以上のときだけ出す
    constexpr const char* MODE_SOON = "準備中";

    /// @brief モードの名前（タイトルのカードと、マッチング中の表示）
    inline const char* ModeName(GameMode m)
    {
        switch (m)
        {
        case GameMode::Team:       return "2対2";
        case GameMode::FreeForAll: return "4人戦";
        default:                   return "1対1";
        }
    }
    /// @brief 勝ち方の一文。数はサーバーと同じ表（RuleOf）から渡すので、食い違わない
    inline std::string RoundsToWin(int n) { return std::to_string(n) + "ラウンド先取"; }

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
    /// @brief 頭に選んだモードを付けた形（「1対1：対戦相手を探しています」）。
    ///        「：」をここに書かないとフォントに入らず「?」で描かれる
    inline std::string SearchingFor(GameMode m) { return std::string(ModeName(m)) + "：" + SEARCHING; }
    constexpr const char* SEARCH_CANCEL = "ESC でキャンセル";
    /// @brief 2対2・4人戦のマッチング中に出す。人数がそろうまで始まらないことを伝える
    inline std::string PlayersNeeded(int n) { return std::to_string(n) + "人そろうと始まります"; }
    constexpr const char* MATCH_FOUND = "対戦相手が見つかりました";
    constexpr const char* NO_OPPONENT = "対戦相手が見つかりませんでした";
    constexpr const char* SERVER_UNREACHABLE = "サーバーに接続できませんでした";
    constexpr const char* RETURNING_TO_TITLE = "タイトルに戻ります";

    // --- 443番の中継（N2b） ---
    constexpr const char* RELAY_MARK = "Relay (TCP 443)";   // 試合中の左上の印（回線の数字と同じく英語）
    constexpr const char* RELAY_SWITCHING = "UDP の返事が3秒ないため、443番の中継でつないでいます";
    constexpr const char* RELAY_ACTIVE = "443番の中継でつないでいます";

    // --- マッチングを断られたとき（理由ごと） ---
    constexpr const char* VER_CLIENT_OLD = "このゲームの ver が古いため、接続できません";
    constexpr const char* VER_UPDATE = "最新の ver に更新してください";
    constexpr const char* VER_SERVER_OLD = "サーバーの ver が古いため、接続できません";
    constexpr const char* MAINTENANCE = "メンテナンス中です";
    constexpr const char* MODE_CLOSED = "このモードは今は遊べません";
    constexpr const char* NO_FREE_SERVER = "空いているサーバーがありません";
    constexpr const char* TRY_LATER = "しばらくしてから、もう一度お試しください";
    /// @brief ver の食い違いを数字で見せる。サーバーが受け付ける ver に幅があるときは「3〜4」、
    ///        分からないとき（サーバーが古くて ver を送ってこない）は「?」
    inline std::string VerInfo(int serverMin, int serverMax, int client)
    {
        std::string s = (serverMax == 0) ? "?"
            : (serverMin == serverMax) ? std::to_string(serverMax)
            : std::to_string(serverMin) + "〜" + std::to_string(serverMax);
        return "サーバー ver " + s + " / このゲーム ver " + std::to_string(client);
    }

    // --- 接続診断（N1）。タイトルの右下のボタンと、サーバーにつながらなかったときに出す ---
    constexpr const char* DIAG_TITLE = "接続診断";   // 画面の見出しとタイトルのボタン
    constexpr const char* DIAG_AUTO = "サーバーにつながらなかったので、回線を調べました";
    constexpr const char* DIAG_STARTING = "回線を調べます";   // マッチングの画面で、つながらなかったときに出す
    constexpr const char* DIAG_LOBBY = "ロビー（UDP 7778）";
    constexpr const char* DIAG_GAME = "ゲームサーバー（UDP 7800〜7803）";
    constexpr const char* DIAG_STUN_A = "STUN（UDP 3478）";
    constexpr const char* DIAG_STUN_B = "STUN（UDP 3479）";
    constexpr const char* DIAG_STUN_LATER = "数秒あとの STUN（UDP 3478）";
    constexpr const char* DIAG_LOCAL = "手元の住所";
    constexpr const char* DIAG_PROXY = "プロキシの設定";
    constexpr const char* DIAG_RUNNING = "調べています";   // 後ろに . を0〜3個付けて動かす
    constexpr const char* DIAG_NO_REPLY = "届きません";
    constexpr const char* DIAG_SKIPPED = "－";
    /// @brief 届いた項目の値（「届きました 45ms（1回目）」）
    inline std::string DiagReached(int rttMs, int attempt)
    {
        return "届きました " + std::to_string(rttMs) + "ms（" + std::to_string(attempt) + "回目）";
    }
    /// @brief ゲームサーバーの行。答えたポートを頭に付ける（「7801 から届きました 45ms（1回目）」）
    inline std::string DiagReachedFrom(int port, int rttMs, int attempt)
    {
        return std::to_string(port) + " から" + DiagReached(rttMs, attempt);
    }
    constexpr const char* DIAG_PROXY_NONE = "なし";
    constexpr const char* DIAG_PROXY_MANUAL = "あり（手で設定）：";
    constexpr const char* DIAG_PROXY_AUTO = "あり（自動）：";
    constexpr const char* DIAG_PROXY_UNKNOWN = "読めませんでした";
    // 443番の中継の行（N2b）
    constexpr const char* DIAG_RELAY = "中継（TCP 443）";
    constexpr const char* RELAY_PATH_SETTINGS = "Windows の設定の道";
    constexpr const char* RELAY_PATH_DIRECT = "プロキシを通さずに";
    constexpr const char* RELAY_PATH_PROXY = "指定のプロキシ";
    /// @brief 中継の行の届いた値（「届きました 21ms（プロキシを通さずに）」）
    inline std::string DiagRelayReached(int rttMs, const char* path)
    {
        return "届きました " + std::to_string(rttMs) + "ms（" + path + "）";
    }
    constexpr const char* DIAG_RELAY_FAILED = "開けません";   // 理由は下の欄に出す
    constexpr const char* DIAG_RELAY_NO_REPLY = "開きましたが、ロビーから返事がありません";
    constexpr const char* DIAG_RELAY_TIMEOUT = "中継の返事を待ちきれませんでした";
    // 結果
    constexpr const char* DIAG_OK = "UDP で遊べます";
    constexpr const char* DIAG_OK_RELAY = "443番の中継で遊べます";
    constexpr const char* DIAG_NG = "つながりません";
    constexpr const char* DIAG_CAUSE_RELAY = "UDP は届きませんが、自動で 443番の中継に切り替えて遊べます";
    constexpr const char* DIAG_CAUSE_GAME = "ゲームサーバーの UDP（7800〜7803）だけが届きません";
    constexpr const char* DIAG_CAUSE_LOBBY = "ロビーの UDP（7778）だけが届きません";
    constexpr const char* DIAG_CAUSE_PORTS = "ゲームの UDP だけが届きません（STUN は届きました）";
    constexpr const char* DIAG_CAUSE_NONE = "どこからも返事が来ません。回線で UDP が塞がれているか、サーバーが止まっています";
    constexpr const char* DIAG_CAUSE_NAME = "サーバーの住所を引けませんでした";
    constexpr const char* DIAG_CAUSE_PROXY = "プロキシを通す回線では、UDP が通らないことがあります";
    inline std::string DiagVersionMismatch(int server, int client)
    {
        return "サーバーの ver " + std::to_string(server) + " と、このゲームの ver " + std::to_string(client) + " が違います";
    }
    // NAT について、観測から言えること（種類は断定しない）
    constexpr const char* DIAG_NAT_NONE = "NAT なし（外から見た住所が手元と同じです）";
    constexpr const char* DIAG_NAT_BEHIND = "NAT の内側です。サーバー型なので、NAT の種類によらず遊べます";
    constexpr const char* DIAG_NAT_PORT_KEPT = "手元のポートが、そのまま外でも使われました";
    constexpr const char* DIAG_NAT_BY_DEST = "宛先によって、外向きのポートが変わりました";
    constexpr const char* DIAG_NAT_SAME_DEST = "宛先のポートが変わっても、外向きのポートは同じでした";
    constexpr const char* DIAG_NAT_SAME_DEST_NOTE = "（宛先の IP が変わったときの振る舞いは、この調べ方では分かりません）";
    constexpr const char* DIAG_NAT_OVER_TIME = "数秒あけたら、外向きのポートが変わりました";
    constexpr const char* DIAG_NOTE = "この結果はこの瞬間のもので、回線によって変わることがあります";

    // --- 試合中 ---
    constexpr const char* WAITING_OPPONENT = "対戦相手を待っています...";
    constexpr const char* RECONNECTING = "再接続しています...";
    constexpr const char* OPPONENT_DISCONNECTED = "対戦相手の接続が切れました";
    // 切れた側が戻るか選ぶ（版7）
    constexpr const char* RECONNECT_UNTIL_END = "試合が終わるまで戻れます";   // 2対2・4人戦は席が試合の終わりまで空いている
    constexpr const char* RECONNECT_LEAVE_HINT = "Esc：試合から抜ける";
    constexpr const char* LEAVING = "試合から抜けています...";
    constexpr const char* RESUME_ASK_KEYS = "Enter：試合に戻る　　Esc：試合から抜ける";
    /// @brief 起動し直したときの問い（「2対2：進行中の試合があります」）
    inline std::string ResumeAsk(GameMode m) { return std::string(ModeName(m)) + "：進行中の試合があります"; }
    constexpr const char* ELIMINATED = "ELIMINATED";
    inline std::string NextRound(int sec) { return "NEXT " + std::to_string(sec); }
    inline std::string DrawNextRound(int sec) { return "DRAW - NEXT " + std::to_string(sec); }
    /// @brief 人の呼び方。名前の仕組みがまだ無いので、席の番号（1〜4）で呼ぶ
    inline std::string PlayerName(int slot) { return "P" + std::to_string(slot + 1); }
    inline std::string KilledBy(int slot) { return PlayerName(slot) + " に倒された"; }
    constexpr const char* KILLED = "倒された";   // 倒した人が分からないとき
    constexpr const char* SPECTATING = "観戦中";
    constexpr const char* SPECTATE_HINT = "左クリックで次の人 / 右クリックで前の人";
    constexpr const char* YOU = "あなた";        // キルログ・4人戦の得点・順位表での自分の呼び方
    constexpr const char* HEADSHOT = "HS";       // キルログのヘッドショットの印
    /// @brief キルログに出す、ほかの人の接続の知らせ（A2）。state は PCONN_*
    inline std::string ConnLine(const std::string& name, int state)
    {
        switch (state)
        {
        case PCONN_DROPPED: return name + " の接続が切れました";
        case PCONN_BACK:    return name + " が戻りました";
        case PCONN_LEFT:    return name + " が試合から抜けました";
        default:            return name + " が試合から外されました";
        }
    }
    /// @brief 4人戦の得点の箱の下に出す、いない理由（A2）
    inline const char* AwayTag(int state)
    {
        return state == PCONN_LEFT ? "抜けた" : state == PCONN_KICKED ? "外された" : "切断中";
    }

    // --- オプション ---
    constexpr const char* OPTIONS = "オプション";
    constexpr const char* OPTIONS_CLOSE = "ESC で閉じる";
    constexpr const char* OPT_LEAVE = "試合から抜ける";              // 試合中だけ出す（版7）
    constexpr const char* OPT_LEAVE_CONFIRM = "もう一度押すと抜けます";
    constexpr const char* OPT_SENSITIVITY = "マウス感度";
    constexpr const char* OPT_VOLUME = "音量";
    constexpr const char* OPT_FOV = "視野角";
    constexpr const char* OPT_STATS = "画面に出す数字";   // 右の列の見出し（H2）
    constexpr const char* OPT_DISPLAY = "表示（Alt+Enter）";   // 右の列のいちばん上
    /// @brief 表示の形の値（押すたびに ウィンドウ ↔ 全画面）
    inline const char* DisplayModeName(bool borderless) { return borderless ? "全画面（ボーダーレス）" : "ウィンドウ"; }
    constexpr const char* OPT_ROUTE = "通信の経路";       // 右の列の2行目（N2b）
    /// @brief 通信の経路の値（押すたびに 自動 ↔ いつも中継）。自動で中継へ切り替えた後は、そう添える
    inline const char* RouteName(bool alwaysRelay, bool switched)
    {
        return alwaysRelay ? "いつも中継" : switched ? "自動（いまは中継）" : "自動";
    }
    /// @brief 数字の出し方。VALORANT の Hide / Show Text Only / Show Graph Only / Show Both と同じ4つ（H2）
    inline const char* StatModeName(int mode)
    {
        switch (mode)
        {
        case 1:  return "文字";
        case 2:  return "グラフ";
        case 3:  return "両方";
        default: return "出さない";
        }
    }

    // --- 回線とフレームの数字・警告（H2）。名前は VALORANT に合わせて英語で出す ---
    /// @brief 数字の名前。並びは GameSettings::Stat と同じ
    inline const char* StatName(int stat)
    {
        static const char* const names[] =
        {
            "Network RTT", "Network RTT Jitter", "Packet Loss", "Incoming Packet Loss",
            "Outgoing Packet Loss", "Client FPS", "Server Tick Rate", "Fairness Delay", "Encryption",
        };
        return (stat >= 0 && stat < (int)(sizeof(names) / sizeof(names[0]))) ? names[stat] : "";
    }
    /// @brief 警告（VALORANT の Instability Indicators と同じ4つ）
    constexpr const char* WARN_HIGH_PING = "High Average Ping";
    constexpr const char* WARN_NETWORK_PROBLEM = "Network Problem";
    constexpr const char* WARN_LOW_CLIENT_FPS = "Low Client FPS";
    constexpr const char* WARN_LOW_SERVER_FPS = "Low Server FPS";

    // --- 結果 ---
    constexpr const char* RESULT_VICTORY = "VICTORY";
    constexpr const char* RESULT_DEFEAT = "DEFEAT";
    constexpr const char* RESULT_DRAW = "DRAW";
    constexpr const char* RESULT_CONNECTION_LOST = "接続が切れました";
    constexpr const char* RESULT_CANCELLED = "試合中止";
    constexpr const char* RESULT_KICKED = "試合から外されました";              // 版6：サーバーが不正な操作を見つけた
    constexpr const char* RESULT_KICKED_REASON = "不正な操作が見つかったため、この試合には戻れません";
    constexpr const char* RESULT_LEFT = "試合から抜けました";                  // 版7：自分で抜けた
    constexpr const char* RESULT_LEFT_REASON = "この試合には戻れません（試合はほかの人で続きます）";
    // 「接続が切れました」「試合中止」の理由（A2）
    constexpr const char* REASON_GAVE_UP = "時間内にサーバーへ戻れませんでした";
    constexpr const char* REASON_MATCH_OVER = "戻ろうとしたときには、試合はもう終わっていました";
    constexpr const char* REASON_NO_OPPONENT = "ほかのプレイヤーが時間内に入ってきませんでした";
    constexpr const char* REASON_NO_START = "サーバーから試合の始まりが届きませんでした";
    constexpr const char* REASON_NO_SESSION = "サーバーにこの試合がありませんでした";
    constexpr const char* REASON_VERSION = "サーバーとこのゲームの ver が違います";
    /// @brief 4人戦の順位表の順位（同点は同じ順位）
    inline std::string Rank(int n) { return std::to_string(n) + "位"; }
    inline std::string BackToTitleIn(int sec) { return std::to_string(sec) + " 秒後にタイトルへ戻ります"; }
    constexpr const char* RESULT_CONFIRM = "クリックまたは Enter でタイトルへ";
}
