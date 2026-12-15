/**
 * @file MatchmakingScene.h
 * @brief マッチングの画面：開いたらすぐに相手を探し、
 *        見つかったらゲームサーバーに繋いで GameScene へ渡す。
 */

#pragma once
#include "Scene/Scene.h"
#include "Network/MatchmakingClient.h"
#include "Network/NetworkManager.h"
#include "Net/GameMode.h"
#include "UI/UiParts.h"
#include <string>
#include <cstdint>
#include <memory>

class Graphics;
class AudioManager;
class RangeScene;

/**
 * @enum MatchmakingState
 * @brief マッチングの画面が今どの段階か。
 */
enum class MatchmakingState
{
    Idle,       ///< 開いたところ。最初の更新で探し始める（ログインしていれば、先に参加券をもらう）
    Ticket,     ///< ランクサーバーから参加券をもらっている（ログインしている人だけ。B2c）
    Searching,  ///< ロビーにつなぎ（握手まで）、列に並んで、試合が決まるのを待っている
    Found,      ///< 決まって、ゲームサーバーに繋いでいる
    Failed,     ///< サーバーに届かなかった。知らせを出してからタイトルへ
};

/**
 * @class MatchmakingScene
 * @brief キーを待たずに相手を探す（タイトル画面でもうキーを押してもらっている）。
 *        ESC、誰も見つからない探索、届かないサーバーは、どれもタイトルへ戻る。
 *        無人の展示機がこの画面で止まったままにならないようにするため。
 */
class MatchmakingScene : public Scene
{
public:
    /**
     * @brief コンストラクタ。
     * @param graphics  描画
     * @param net       NetworkManager。ゲームサーバーに繋ぐのに使う
     * @param audio     音。待っている間の射撃場で使う
     * @param serverIp  マッチングサーバーとゲームサーバーの住所
     * @param mode      並ぶモード（タイトルで選んだもの）
     */
    MatchmakingScene(Graphics& graphics, NetworkManager& net, AudioManager& audio, const std::string& serverIp, GameMode mode);
    ~MatchmakingScene();

    void Update(float dt, Graphics& g) override;
    void Draw(Graphics& g) override;
    bool IsFinished() const override;

    /// @brief 決まったら GameScene、取りやめや失敗の後はタイトル。サーバーに届かなかったときは接続診断
    SceneType GetNextScene() const override;

private:
    /// @brief 探す流れを1フレーム進める（参加券 → ロビー → 列 → 決まる・失敗）。射撃場にいても同じに回す
    void UpdateState(float dt);
    /// @brief 待っている間に出す文（「1対1：対戦相手を探しています」。参加券を待つ間は別の文）
    std::string WaitingText() const;
    /// @brief マッチングサーバーに繋ぎ始める（待たない。並ぶのは握手が済んでから）。
    void StartMatching();
    /// @brief ロビーとの握手を待つ。済んだら並ぶ。UDP で3秒つながらなければ中継へ切り替え、
    ///        中継でもつながらなければ失敗にする（N2b）
    void UpdateConnecting(float dt);

    /// @brief 失敗の理由。画面に出す言葉と、タイトルへ自分で戻るかを決める（step3）
    enum class FailReason
    {
        Unreachable,    ///< サーバーに繋がらなかった
        NoOpponent,     ///< 30秒探して誰もいなかった
        ClientTooOld,   ///< このゲームの ver が古い。キーを押すまでタイトルへ戻らない
        ServerTooOld,   ///< サーバーの ver が古い（デプロイの途中など）
        Maintenance,    ///< メンテナンス中
        ModeClosed,     ///< そのモードを遊べるサーバーが無い
        NoFreeServer,   ///< 空いているサーバーが無い
        InMatch,        ///< このアカウントは前の試合がまだ続いている（参加券を断られた。B2c）
        Duplicate,      ///< 同じアカウントがほかの場所で並んだ（ロビーが古いこちらを断った。B2c）
    };
    /// @brief ロビーが返した理由（REJECT_*）と ver から、失敗の理由を決める
    FailReason FailFromReject() const;

    NetworkManager& network;
    AudioManager& audio;
    /// @brief 待っている間の射撃場。F を押すと作り、決まった・やめた・失敗したら消す。無ければ今までの画面
    std::unique_ptr<RangeScene> range;
    bool prevRangeKey = true;   ///< F を押した瞬間だけ射撃場に入るため
    MatchmakingClient matchClient;
    std::string       serverIp;
    GameMode          mode;   ///< 並ぶモード
    MatchmakingState  state;
    bool              finished = false;

    MatchFoundPacket  foundPacket{};
    bool              pendingDisconnect = false; ///< 試合が決まった。次の更新で抜ける
    bool              pendingReject = false;     ///< ロビーに断られた。ENet の処理が終わってから畳む

    float elapsed = 0.0f;     ///< 探している秒数
    float failTimer = 0.0f;   ///< 失敗の知らせを出している秒数
    bool  toTitle = false;    ///< 試合ではなくタイトルへ戻る
    bool  toDiag = false;     ///< サーバーに届かなかったので、接続診断へ（N1）
    FailReason failReason = FailReason::Unreachable;   ///< 失敗の理由
    uint8_t    rejectReason = 0;                      ///< ロビーが返した理由（REJECT_*）
    uint16_t   serverMinVer = 0, serverMaxVer = 0;    ///< 断られたときの、サーバーが受け付ける ver（分からなければ 0）
    UiParts::PressGate failGate;   ///< ver が古いとき・前の試合が続いているとき（B2c）に、キーを押したらタイトルへ戻るため
    bool  lobbyLost = false;      ///< 探している途中でロビーとの接続が切れ、繋ぎ直している
    float lobbyLostElapsed = 0.0f; ///< 切れてからの秒数
    ENetHost* lobbyHost = nullptr;     ///< ロビー用のホスト（NetworkManager の持ち物。中継へ切り替えるときにも使う）
    bool  joined = false;              ///< ロビーとの握手が済み、列に並んだ
    float connectElapsed = 0.0f;       ///< 今の道（UDP か中継）でつなぎ始めてからの秒数
    bool  switchedToRelay = false;     ///< この画面で UDP から中継へ切り替えた（理由を出す）
    uint32_t    ticketRequest = 0;     ///< 待っている参加券の頼み（B2c）
    float       ticketElapsed = 0.0f;  ///< 参加券を待っている秒数
    std::string ticketNotice;          ///< 参加券をもらえずゲストで探すときの1行（B2c）

    /// @brief 誰も見つからない探索を諦めるまでの秒数。デモのボットがいつも並んでいるので、
    ///        実際にこれが効くのはサーバーが落ちているときだけ。
    static constexpr float SEARCH_TIMEOUT = 30.0f;
    /// @brief 4人そろう必要があるモード（2対2・4人戦）で諦めるまでの秒数。そろうまで時間がかかる（step4c）
    static constexpr float SEARCH_TIMEOUT_FOUR = 90.0f;
    /// @brief 失敗の知らせを出しておく秒数。その後タイトルへ戻る。
    static constexpr float FAIL_SHOW = 3.0f;
    /// @brief ロビーが切れてから繋ぎ直しを試す長さ。ロビーの再起動は1〜2秒で済む
    static constexpr float LOBBY_RETRY_WINDOW = 10.0f;
    /// @brief UDP でこれだけつながらなければ、443番の中継へ切り替える（N2b）
    static constexpr float RELAY_SWITCH_SEC = 3.0f;
    /// @brief 中継でつなぐのを待つ長さ。プロキシで失敗してから直接も試すので、UDP より長く待つ
    static constexpr float RELAY_CONNECT_TIMEOUT = 10.0f;
    /// @brief 参加券を待つ長さ。過ぎたらゲストとして探し始める（展示でランクサーバーが止まっていても遊べるように。B2c）
    static constexpr float TICKET_WAIT = 6.0f;

    static constexpr uint16_t MATCH_PORT = 7778;  ///< マッチングサーバー（ロビー）のポート
    // ゲームサーバーの住所とポートは MatchFound で受け取る
};