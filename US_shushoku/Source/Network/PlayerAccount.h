#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "Net/GameMode.h"
#include "Network/PlayerApiClient.h"

/**
 * @file PlayerAccount.h
 * @brief このゲームのプレイヤーのアカウント（B2b）：ログインしているか・表示名・自分の段位と、ログインの保存。
 *        画面は Login などで頼み、返ってきた番号で TakeResult を見る。返事を処理するのはこの係なので、
 *        頼んだ画面が先に閉じても、ログインの状態は正しく変わる（今の画面のものでない返事は、画面が見ないだけ）。
 *        「ログイン状態を保存する」を選んだときだけ、トークンを DPAPI（その Windows のユーザーだけが戻せる形）で包み、
 *        exe の隣の login.dat に置いて次の起動で使う。保存しないときはメモリにだけ持つ（サーバー側で12時間）。
 *        並ぶ前に RequestJoinTicket で参加券をもらい、JoinQueue の後ろに付ける（B2c。もらえなければゲストとして並ぶ）。
 */
class PlayerAccount
{
public:
    /// @brief モードごとの段位（/api/me）。並びは GameMode と同じ（1対1・2対2・4人戦）
    struct ModeInfo
    {
        int64_t matches = 0;
        int64_t wins = 0;
        int64_t placementsLeft = 5;   ///< 判定中の残り。0 なら tier を出す
        std::string tier;             ///< bronze〜master（判定中は空）
        int division = 0;             ///< 1〜3
    };
    /// @brief 頼んだことの結果。message は画面にそのまま出す言葉
    struct Result
    {
        bool ok = false;
        std::string message;
        std::string recoveryCode;   ///< 登録・復旧で ok のとき（見せるのは1回だけ）
        std::vector<uint8_t> ticket;   ///< 参加券で ok のとき（JoinQueue の後ろにそのまま付ける。B2c）
        bool inMatch = false;          ///< 参加券を断られた理由が「試合中」（B2c）
        std::string body;              ///< 戦績（R3a）で ok のとき、返事の JSON をそのまま（MatchRecords で読む）。リプレイ（R3b）はファイルの中身
    };

    static PlayerAccount& Get();

    /// @brief 起動時に1度。宛先を決め、保存したログインがあれば読んで、まだ使えるかを /api/me で確かめ始める
    void Start(const std::string& serverIp, const std::string& profile);
    /// @brief 毎フレーム（SceneManager から）。届いた返事を処理する
    void Update();
    /// @brief 終了時
    void Stop();

    bool LoggedIn() const { return !token.empty(); }
    const std::string& DisplayName() const { return displayName; }
    /// @brief 段位を読めたか（読んでいる途中・つながらないときは false）
    bool HasMe() const { return hasMe; }
    /// @brief 段位を読んでいる途中か
    bool LoadingMe() const { return meTicket != 0; }
    const std::string& Season() const { return season; }
    const ModeInfo& Mode(int mode) const { return modes[(mode >= 0 && mode < 3) ? mode : 0]; }
    /// @brief 自分の情報の取り直しを頼む。前に頼んでから minIntervalSec たっていなければ何もしない
    void RefreshMe(float minIntervalSec);
    /// @brief タイトルに一度だけ出す知らせ（ログインが切れた・削除した など）。取り出したら空になる
    std::string TakeNotice();

    uint32_t Login(const std::string& loginId, const std::string& password, bool remember);
    uint32_t Register(const std::string& loginId, const std::string& password, const std::string& displayName);
    uint32_t Recover(const std::string& loginId, const std::string& code, const std::string& newPassword);
    uint32_t ChangeDisplayName(const std::string& name);
    uint32_t Delete(const std::string& password);
    /// @brief 並ぶ前に参加券をもらう（B2c）。ok なら Result::ticket、試合中なら Result::inMatch
    uint32_t RequestJoinTicket(GameMode mode);
    /// @brief 自分の戦績を20件（R3a）。before は前のページの最後の試合の番号（0 なら新しい方から）。ok なら Result::body に JSON
    uint32_t ListMatches(int64_t before);
    /// @brief 試合の表（R3a）。ok なら Result::body に JSON
    uint32_t LoadMatch(int64_t id);
    /// @brief リプレイを落とす（R3b）。ok なら Result::body にファイルの中身（バイトの列）
    uint32_t DownloadReplay(int64_t id);
    /// @brief ログアウト。手元はすぐにログアウトし、サーバーへは知らせるだけ（つながらなくてもログアウトできる）
    void Logout();
    /// @brief 頼んだことが終わっていれば結果を out に入れて true（取り出せるのは1回だけ）
    bool TakeResult(uint32_t ticket, Result& out);

private:
    enum class Op { Me, Login, Register, Recover, Rename, Delete, Logout, Ticket, Matches, Match, Replay };
    struct PendingOp
    {
        Op op = Op::Me;
        std::string token;     ///< 頼んだときのトークン（返事が来るまでにログインし直していたら、古い返事は使わない）
        bool remember = false;
    };

    std::string token;          ///< ログインのトークン（16進64文字）。空＝ログインしていない
    std::string displayName;
    bool remembered = false;    ///< login.dat に保存しているか
    bool local = false;         ///< 手元のランクサーバーにつないでいる（つながらない理由の言葉を変える）
    bool hasMe = false;
    std::string season;
    ModeInfo modes[3];
    uint32_t meTicket = 0;      ///< 取り直し中の /api/me
    uint64_t lastMeMs = 0;      ///< 最後に /api/me を頼んだ時刻（GetTickCount64）
    std::string notice;
    std::map<uint32_t, PendingOp> pending;
    std::map<uint32_t, Result> done;

    uint32_t Send(Op op, const char* method, const char* path, const std::string& body, bool remember = false);
    void Finish(uint32_t id, const Result& r);
    /// @brief ログインしていない形に戻し、保存も消す
    void ClearLogin();
    /// @brief 返事を、画面に出す言葉にする
    std::string ErrorText(const PlayerApiClient::Response& r, Op op) const;
};
