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
#include <cstdint>
#include <cstdio>
#include <string>
#include "Net/GameMode.h"
#include "Net/Packets.h"

namespace UiText
{
    // --- タイトル ---
    constexpr const char* GAME_TITLE = "FAIR ARENA";
    constexpr const char* TITLE_START = "クリックまたは Enter でスタート";
    constexpr const char* MODE_HINT = "← → でモードを選ぶ";   // 選べるモードが2つ以上のときだけ出す
    constexpr const char* TITLE_ESC_HINT = "オプション / 操作方法";   // タイトルの左上の ESC のボタン。操作の説明は ESC の画面にある
    constexpr const char* MODE_SOON = "準備中";

    // --- タイトルのイントロ（起動したときだけ。短い英語にする） ---
    constexpr const char* INTRO_CONNECTING = "CONNECTING";        // 後ろに点を 1〜3 個つけて動かす
    constexpr const char* INTRO_CONNECTED = "CONNECTED 4/4";
    constexpr const char* INTRO_FAIR = "FAIRNESS DELAY";          // いちばん遅い人の入力が着くまで待つ
    constexpr const char* INTRO_SYNCED = "SYNCED";                // そろったので、全員へ同時に返す
    constexpr const char* INTRO_SKIP = "CLICK / ESC TO SKIP";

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

    // --- 参加券（B2c。ログインしている人が並ぶ前にランクサーバーからもらう） ---
    constexpr const char* TICKET_WAITING = "参加券をもらっています";
    constexpr const char* TICKET_IN_MATCH = "このアカウントの前の試合がまだ続いています";
    constexpr const char* TICKET_IN_MATCH_NOTE = "その試合が終わると並べます（抜けた試合も、決着までは席が残ります）";
    constexpr const char* TICKET_IN_MATCH_GUEST = "すぐに遊ぶときは、ログアウトしてゲストで並んでください";
    constexpr const char* TICKET_OFF = "サーバーが参加券を出していません";
    constexpr const char* TICKET_TIMEOUT = "ランクサーバーの返事がありません";
    /// @brief 参加券をもらえずゲストで探すときの1行（マッチング中に出す）
    inline std::string TicketNotice(const std::string& why) { return "ゲストとして探しています（" + why + "）"; }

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
    constexpr const char* DUPLICATE_QUEUE = "同じアカウントがほかの場所で並びました";   // ロビーが古い方を断った（B2c）
    constexpr const char* DUPLICATE_QUEUE_NOTE = "ここでは探すのをやめました";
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

    // --- アカウント（B2b）。タイトルの右上のボタンと、ログイン・登録・復旧・アカウントの画面 ---
    constexpr const char* ACC_BUTTON = "ログイン / 新規登録";   // タイトルの右上（ログインしていないとき）
    constexpr const char* ACC_LOGIN = "ログイン";
    constexpr const char* ACC_REGISTER = "新しく登録";
    constexpr const char* ACC_RECOVER = "パスワードを変える（復旧コード）";
    constexpr const char* ACC_FORGOT = "パスワードを忘れたとき";
    constexpr const char* ACC_BACK_TO_LOGIN = "ログインへ戻る";
    constexpr const char* ACC_CODE_TITLE = "復旧コード";
    constexpr const char* ACC_ACCOUNT = "アカウント";
    constexpr const char* ACC_DELETE_TITLE = "アカウントを削除";
    // 入力欄の見出し
    constexpr const char* ACC_FIELD_LOGIN_ID = "ログイン ID";
    constexpr const char* ACC_FIELD_LOGIN_ID_NEW = "ログイン ID（英数字と _、3〜16文字。人には見せません）";
    constexpr const char* ACC_FIELD_NAME_NEW = "表示名（英数字と _、3〜16文字。ほかの人に見えます）";
    constexpr const char* ACC_FIELD_PASSWORD = "パスワード";
    constexpr const char* ACC_FIELD_PASSWORD_NEW = "パスワード（8〜64文字の英数字と記号）";
    constexpr const char* ACC_FIELD_NEW_PASSWORD = "新しいパスワード（8〜64文字の英数字と記号）";
    constexpr const char* ACC_FIELD_PASSWORD_AGAIN = "パスワード（もう一度）";
    constexpr const char* ACC_FIELD_CODE = "復旧コード（登録のときに出た16文字）";
    constexpr const char* ACC_FIELD_RENAME = "新しい表示名（1日に1回まで）";
    constexpr const char* ACC_FIELD_CONFIRM_PASSWORD = "パスワード（確認のため）";
    constexpr const char* ACC_REMEMBER = "ログイン状態を保存する（7日・この PC だけ）";
    // ボタン
    constexpr const char* ACC_DO_LOGIN = "ログイン";
    constexpr const char* ACC_DO_REGISTER = "登録する";
    constexpr const char* ACC_DO_RECOVER = "パスワードを変える";
    constexpr const char* ACC_DO_COPY = "コピー";
    constexpr const char* ACC_DO_NOTED = "控えた";
    constexpr const char* ACC_DO_RENAME = "変える";
    constexpr const char* ACC_DO_LOGOUT = "ログアウト";
    constexpr const char* ACC_DO_DELETE = "削除する";
    constexpr const char* ACC_DO_CANCEL = "やめる";
    constexpr const char* ACC_SENDING = "送っています...";
    constexpr const char* ACC_LOGGING_IN = "ログインしています...";
    // 案内
    constexpr const char* ACC_KEYS = "Tab：次の欄　　Enter：送る　　ESC：戻る";
    constexpr const char* ACC_CODE_NOTE1 = "パスワードを忘れたときは、この16文字でパスワードを変えられます";
    constexpr const char* ACC_CODE_NOTE2 = "今だけ表示します（あとからは見られません）。書き写すか、コピーして保管してください";
    constexpr const char* ACC_CODE_COPIED = "コピーしました";
    constexpr const char* ACC_CODE_KEYS = "「控えた」を押すと先へ進みます";
    constexpr const char* ACC_DELETE_NOTE1 = "削除すると、ログイン ID・表示名・段位は元に戻せません";
    constexpr const char* ACC_DELETE_NOTE2 = "試合の記録は、名前を消して残ります";
    constexpr const char* ACC_ME_LOADING = "段位を読み込んでいます";
    constexpr const char* ACC_ME_OFFLINE = "段位を読めませんでした（サーバーにつながりません）";
    inline std::string AccNameLine(const std::string& name) { return "表示名：" + name; }
    // うまくいったとき・タイトルに出す知らせ
    constexpr const char* ACC_RENAMED = "表示名を変えました";
    constexpr const char* ACC_NOTICE_DELETED = "アカウントを削除しました";
    constexpr const char* ACC_NOTICE_LOGGED_OUT = "ログアウトしました";
    // 入力の誤り（送る前に画面で見る分と、サーバーの返事）
    constexpr const char* ACC_ERR_EMPTY = "ID とパスワードを入れてください";
    constexpr const char* ACC_ERR_NO_PASSWORD = "パスワードを入れてください";
    constexpr const char* ACC_ERR_LOGIN_ID_RULE = "ログイン ID は英数字と _ の3〜16文字です";
    constexpr const char* ACC_ERR_NAME_RULE = "表示名は英数字と _ の3〜16文字です";
    constexpr const char* ACC_ERR_PASSWORD_RULE = "パスワードは空白を除く英数字と記号の8〜64文字です";
    constexpr const char* ACC_ERR_PASSWORD_MISMATCH = "パスワード（もう一度）が合いません";
    constexpr const char* ACC_ERR_CODE_RULE = "復旧コードは16文字です（- は無くても構いません）";
    constexpr const char* ACC_ERR_LOGIN = "ID かパスワードが違います";
    constexpr const char* ACC_ERR_RECOVER = "ID か復旧コードが違います";
    constexpr const char* ACC_ERR_WRONG_PASSWORD = "パスワードが違います";
    constexpr const char* ACC_ERR_LOGIN_ID_TAKEN = "このログイン ID は使われています";
    constexpr const char* ACC_ERR_NAME_TAKEN = "この表示名は使われています";
    constexpr const char* ACC_ERR_SESSION = "ログインが切れました。もう一度ログインしてください";
    constexpr const char* ACC_ERR_ELSEWHERE = "別の場所でログインしたため、ログアウトしました";   // ログインは1か所だけ（B2c）
    constexpr const char* ACC_ERR_TOO_MANY = "続けて送りすぎました。1分ほど待ってから、もう一度";
    constexpr const char* ACC_ERR_BUSY = "サーバーが混んでいます。少し待ってから、もう一度";
    inline std::string AccLocked(int64_t minutes)
    {
        return "失敗が続いたため、あと " + std::to_string(minutes) + " 分はこの回線からログインできません";
    }
    inline std::string AccTooSoon(int64_t hours)
    {
        return "表示名を変えられるのは1日に1回です（あと " + std::to_string(hours) + " 時間）";
    }
    inline std::string AccErrHttp(int status) { return "サーバーに断られました（HTTP " + std::to_string(status) + "）"; }
    // つながらないとき
    constexpr const char* ACC_NET_NAME = "サーバーの住所を引けません";
    constexpr const char* ACC_NET_CONNECT = "サーバー（TCP 443）につながりません";
    constexpr const char* ACC_NET_LOCAL = "手元のランクサーバー（127.0.0.1:8080）が動いていません";
    constexpr const char* ACC_NET_TIMEOUT = "サーバーの返事がありません（時間切れ）";
    constexpr const char* ACC_NET_CERT = "サーバーの証明書を確かめられません";
    constexpr const char* ACC_NET_CERT_CA = "サーバーの証明書を信じられません（回線のプロキシが暗号を開いて検査しているかもしれません）";
    constexpr const char* ACC_NET_CERT_DATE = "サーバーの証明書の期限が合いません（PC の時計を確かめてください）";
    constexpr const char* ACC_NET_PROXY = "プロキシの自動設定を読めません";
    inline std::string AccNetOther(unsigned code) { return "サーバーにつながりません（WinHTTP " + std::to_string(code) + "）"; }
    // 段位（タイトルのカードとアカウントの画面）
    constexpr const char* TIER_UNKNOWN = "－";   // 段位を読めていないとき
    inline const char* TierName(const std::string& id)
    {
        if (id == "bronze")   return "ブロンズ";
        if (id == "silver")   return "シルバー";
        if (id == "gold")     return "ゴールド";
        if (id == "platinum") return "プラチナ";
        if (id == "diamond")  return "ダイヤ";
        if (id == "master")   return "マスター";
        return "";
    }
    inline std::string TierText(const std::string& id, int division) { return std::string(TierName(id)) + " " + std::to_string(division); }
    inline std::string Placement(int64_t left) { return "判定中（あと " + std::to_string(left) + " 試合）"; }
    inline std::string PlacementShort(int64_t left) { return "判定中 あと" + std::to_string(left) + "試合"; }   // タイトルのカード（幅が狭い）
    inline std::string ModeRecord(int64_t matches, int64_t wins) { return std::to_string(matches) + "試合 " + std::to_string(wins) + "勝"; }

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
    /// @brief ゲスト（ログインしていない人とボット）の呼び方。席の番号（1〜4）を付ける（B2c）。
    ///        ログインして参加券で並んだ人は、サーバーが送ってくる表示名で呼ぶ
    inline std::string GuestName(int slot) { return "ゲスト" + std::to_string(slot + 1); }
    inline std::string KilledBy(const std::string& name) { return name + " に倒された"; }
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
    constexpr const char* OPT_FIRING_ERROR = "シューティングエラー";   // 右の列の3行目。走り・跳び・撃ったときに照準が開くか
    inline const char* FiringErrorName(bool on) { return on ? "動く" : "動かない"; }
    constexpr const char* OPT_GRAPHICS = "描画";          // 右の列の4行目。GPU の重さを選ぶ
    inline const char* GraphicsName(bool fast) { return fast ? "速い" : "きれい"; }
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
    constexpr const char* RESULT_VOID = "試合が打ち切られました";              // B2d-1：誰かのありえない入力で、試合ごと終わった（勝ち負けなし）
    constexpr const char* RESULT_VOID_REASON = "不正な操作が見つかったプレイヤーがいたため、勝敗なしで終わりました";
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

    // ---- 戦績（R3a）。タイトルの右上のボタンから開く ----
    constexpr const char* REC_BUTTON = "戦績";
    constexpr const char* REC_TITLE = "戦績";
    constexpr const char* REC_NEED_LOGIN = "ログインすると戦績を見られます";
    constexpr const char* REC_LOADING = "読み込んでいます…";
    constexpr const char* REC_EMPTY = "まだ試合がありません（ログインして遊んだ試合が残ります）";
    constexpr const char* REC_ERROR = "戦績を読めませんでした";
    constexpr const char* REC_MORE = "もっと見る";
    constexpr const char* REC_BACK = "戻る";
    constexpr const char* REC_PICK = "左の一覧から試合を選んでください";
    constexpr const char* REC_COL_NAME = "名前";
    constexpr const char* REC_COL_KILLS = "キル";
    constexpr const char* REC_COL_DEATHS = "デス";
    constexpr const char* REC_COL_DAMAGE = "ダメージ";
    constexpr const char* REC_COL_ASSISTS = "アシスト";
    constexpr const char* REC_COL_FIRST = "先制";
    constexpr const char* REC_COL_ACCURACY = "命中率";
    constexpr const char* REC_GUEST = "ゲスト";
    constexpr const char* REC_BOT = "ボット";
    constexpr const char* REC_ME = "（自分）";
    constexpr const char* REC_WIN = "勝ち";
    constexpr const char* REC_LOSE = "負け";
    constexpr const char* REC_DRAW = "引き分け";
    constexpr const char* REC_VOID = "打ち切り";
    constexpr const char* REC_NONE = "結果なし";
    constexpr const char* REC_MODE_DUEL = "1対1";
    constexpr const char* REC_MODE_TEAM = "2対2";
    constexpr const char* REC_MODE_FFA = "4人戦";
    constexpr const char* REC_OUT_LEFT = "抜けた";
    constexpr const char* REC_OUT_DROPPED = "切れた";
    constexpr const char* REC_OUT_OUT = "外れた";
    constexpr const char* REC_OUT_KICKED = "外された";
    constexpr const char* REC_MINUTES = "分";
    constexpr const char* REC_SECONDS = "秒";
    constexpr const char* REC_REPLAY_MARK = "リプレイ";
    constexpr const char* REC_REPLAY_NO = "リプレイ：なし（期限が過ぎたか、残せなかった試合）";
    constexpr const char* REC_REPLAY_WATCH = "R  リプレイを見る";
    constexpr const char* REC_REPLAY_DOWNLOADING = "リプレイを落としています…";
    constexpr const char* REC_KEYS = "↑↓：選ぶ　Enter：もっと見る　R：リプレイ　Esc：戻る";
    inline std::string RecKb(int64_t bytes) { return std::to_string((bytes + 1023) / 1024) + " KB"; }

    // リプレイの再生（R3b）
    constexpr const char* REP_TITLE = "リプレイ";
    constexpr const char* REP_GONE = "リプレイの期限が過ぎました";
    constexpr const char* REP_BROKEN = "リプレイを読めませんでした";
    constexpr const char* REP_PAUSED = "一時停止";
    constexpr const char* REP_DOWN = "倒れています";
    constexpr const char* REP_AWAY = "不在";
    constexpr const char* REP_MATCH_END = "試合終了";
    constexpr const char* REP_FREE_CAM = "自由なカメラ";
    constexpr const char* REP_FREE_KEYS = "右ボタンを押しながら動かす：向き　WASD：移動　Q E：上下　Shift：速く";
    constexpr const char* REP_KEYS = "Space：止める・再生　← →：5秒　[ ]：速さ　1〜4：視点　V：見えていたもの　F：自由なカメラ　Esc：戻る";
    inline std::string RepRound(int n) { return "ラウンド " + std::to_string(n); }
    inline std::string RepRoundEnd(int n) { return "ラウンド " + std::to_string(n) + " 終了"; }
    inline std::string RepSpeed(float s) { return s == 0.25f ? "×0.25" : s == 0.5f ? "×0.5" : "×" + std::to_string((int)s); }

    // リプレイ：その人に見えていたもの・検知・ファイルから開く（R3c）
    constexpr const char* REP_SEEN_NONE = "見えていたもの：申告が無いので、本当の位置で描いています";
    inline std::string RepSeen(const std::string& name, int ms)
    {
        return "見えていたもの：" + name + " の画面（" + std::to_string(ms) + " ms 前）　光：本当の位置";
    }
    inline std::string RepMatchId(const std::string& hex) { return "試合 " + hex; }
    /// @brief 検知の種類の名前。並びはゲームサーバーの Detect::Kind（GameServer/Fps/Detector.h）と管理ページと同じ
    inline const char* RepDetectName(int kind)
    {
        static const char* const NAMES[] = { "上下の向きが範囲外", "使っていないボタン", "バッファの申告が上限を超える",
            "届く前の tick を申告", "時間の改造", "古い tick の申告", "入力の詰め込み" };
        return (kind >= 0 && kind < 7) ? NAMES[kind] : "知らない検知";
    }
    inline std::string RepDetectLine(const std::string& name, int kind, uint32_t count, bool line, bool kicked)
    {
        std::string s = name + "：" + RepDetectName(kind) + "（" + std::to_string(count) + "回目）";
        if (kicked) s += "　外した";
        else if (line) s += "　外す線を越えた";
        return s;
    }
    inline std::string RepDetectCount(int n) { return "検知 " + std::to_string(n); }
    inline const char* RepDetectMode(int mode) { return mode == 2 ? "検知：外す" : mode == 1 ? "検知：記録だけ" : "検知：切"; }

    // ---- 射撃場。タイトルの左下のボタンから開く。サーバーにつながない ----
    constexpr const char* RANGE_TITLE = "射撃場";   // 画面の見出しとタイトルのボタン
    constexpr const char* RANGE_BACK = "タイトルへ戻る";   // ESC の設定画面のボタン
    constexpr const char* RANGE_HINT = "F5：記録を消す / ESC：オプション・タイトルへ戻る";
    /// @brief 割合を「（40%）」の形にする。分母が 0 のときは「（－）」
    inline std::string RangePercent(int part, int whole)
    {
        return whole > 0 ? "（" + std::to_string((part * 100 + whole / 2) / whole) + "%）" : std::string("（－）");
    }
    inline std::string RangeHits(int hits, int shots) { return "命中 " + std::to_string(hits) + " / " + std::to_string(shots) + RangePercent(hits, shots); }
    inline std::string RangeHeads(int heads, int hits) { return "HS " + std::to_string(heads) + RangePercent(heads, hits); }
    inline std::string RangeKills(int kills) { return "キル " + std::to_string(kills); }
    /// @brief 今の動く速さを、小数1桁で
    inline std::string RangeSpeed(float speed)
    {
        char b[32];
        snprintf(b, sizeof(b), "速さ %.1f", speed);
        return b;
    }

    // ---- マッチングを待つ間の射撃場。マッチングの画面で F を押すと入る。探すのは裏で続く ----
    constexpr const char* SEARCH_RANGE = "F：射撃場で待つ（探すのは続きます）";   // マッチングの画面の案内
    constexpr const char* RANGE_STOP = "マッチングをやめる";   // 待っている間の、ESC の設定画面のボタン
    constexpr const char* RANGE_HINT_WAIT = "F5：記録を消す / ESC：オプション・マッチングをやめる";
}
