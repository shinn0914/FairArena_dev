/**
 * @file NetworkManager.h
 * @brief ゲームサーバーとの通信を管理するクラス。
 *        Phase3 以降は専用サーバー接続のみをサポートする。
 */
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <cstdint>
#include <winsock2.h>
#include <enet/enet.h>
#include <functional>
#include<string>
#include <fstream>
#include "Net/Packets.h"
#include "Net/SecureEnet.h"
#include "Net/MigrateEnet.h"
#include "Network/DemoFile.h"

 /**
  * @class NetworkManager
  * @brief ゲームサーバーへの接続・送受信・コールバック管理を担う。
  */
class NetworkManager
{
public:
    ~NetworkManager();

    /**
     * @brief SetSessionKey で覚えたゲームサーバーに接続する。
     *        繋ぎ直しも同じ住所へ行うので、引数は取らない。
     * @return 成功した場合 true
     */
    bool ConnectToGameServer();

    /// @brief JoinSession で名乗る鍵と、繋ぐゲームサーバーの住所。
    ///        ConnectToGameServer より前に設定する（住所は MatchFound か session.txt から）。
    /// @param token SESSION_TOKEN_BYTES バイトの鍵
    void SetSessionKey(uint64_t sessionID, const uint8_t* token,
        const std::string& gameHost, uint16_t gamePort);

    /// @brief 次の JoinSession で「戻らずに抜ける」を伝えるか（版7）。SetSessionKey で戻す
    void SetLeaveOnJoin(bool on) { leaveOnJoin = on; }
    /// @brief 自分で試合から抜ける（版7）。今の接続で LeaveMatch を送り、届いてから切る。
    ///        すぐ切ると、サーバーの ENet が同じ受け取りの中で切断を処理するときに LeaveMatch を捨ててしまう
    void SendLeaveMatch(uint8_t reason);

    /// @brief 接続を切断し ENetHost を解放する。
    void Disconnect();

    /// @brief 毎フレーム呼び出してパケットを受信・ディスパッチする。
    void Update();

    /// @brief プレイヤー入力をサーバーに送信する。
    /// @param seq シーケンス番号
     /// @param timestamp クライアント送信時刻（ms）
    /// @param viewTick 入力ごとに、その入力を作ったときに画面に出ていた相手の
    ///        サーバー tick（1/256 tick 単位、0 は無し）
    void SendPlayerInput(uint32_t tick, const uint8_t buttons[3],
        const uint16_t yaw[3], const uint16_t pitch[3], uint16_t bufferTicks,
        const uint32_t viewTick[3]);


    /// @brief マッチメイキング用の一時 ENetHost を作成して返す。
    ENetHost* CreateMatchmakingHost();

    /// @brief CreateMatchmakingHost で作成したホストを破棄する。
    void DestroyMatchmakingHost();

    /// @brief サーバーに接続中か返す。
    bool IsConnected() const;

    // ========================================
    // コールバック（GameScene でセットする）
    // ========================================

    /// @brief ゲーム開始通知。席番号とモードを受け取る。
    /// @param graceMs サーバーが切断スロットを保持する時間
    std::function<void(uint8_t playerID, GameMode mode, uint32_t graceMs)> onGameStart;

    /// @brief 毎フレームの GameState 受信。
    std::function<void(const GameStatePacket&)>    onGameState;

    /// @brief 命中結果受信。
    std::function<void(const HitResultPacket&)>    onHitResult;

    /// @brief 勝敗確定受信。勝ったチーム（MATCH_DRAW なら引き分け）を受け取る。
    std::function<void(uint8_t winnerTeam)>        onGameEnd;

    /// @brief ラウンド終了時に呼ばれるコールバック。
    /// @param roundWinnerTeam このラウンドを取ったチーム（ROUND_DRAW なら引き分け）
    /// @param teamRounds チームごとの獲得ラウンド数（MAX_TEAMS 個）
    /// @param intervalMs 次ラウンドまでのインターバル長(ms)
    std::function<void(uint8_t roundWinnerTeam, const uint8_t* teamRounds,
        uint16_t intervalMs)> onRoundEnd;

    /// @brief ラウンド開始（インターバル終了）時に呼ばれるコールバック。
    std::function<void()>                          onRoundStart;

    /// @brief サーバーへの接続が確立したとき。
    std::function<void()>                          onPeerConnected;

    /// @brief サーバーから切断されたとき。
    std::function<void()>                          onPeerDisconnected;

    /// @brief 試合は始まらない、またはもう無い、とサーバーが言ってきた。
    ///        この後で接続が切られる。回線が切れたのではなく、最終的な結果として扱う。
    std::function<void(uint8_t reason)>            onMatchCancelled;

    /// @brief 相手の接続状態が変わった。第2引数は猶予の残り(ms)
    std::function<void(bool disconnected, uint16_t graceMs)> onPeerStatus;

    /// @brief 不正な操作が見つかったので試合から外された（版6）。この後で接続が切られ、席の鍵も無効になる。
    ///        繋ぎ直さずに結果へ進む。引数は理由（KICK_*、ログに残すだけ）
    std::function<void(uint8_t reason)>            onKicked;

    /// @brief ほかの人の接続が切れた・戻った・抜けた・外された（A2）。引数は席と PCONN_*
    std::function<void(uint8_t slot, uint8_t state)> onPlayerConn;

    /// @brief 席ごとの表示名が届いた（B2c）。GameStart と ResumeSession の後に来る。ゲストの席は空
    std::function<void(const PlayerNamesPacket& p)> onPlayerNames;

    /// @brief サーバーとの RTT(ms) を返す（ENet 計測値。未接続時 0）。
    uint32_t GetRTT() const;

    /// @brief 試合途中への復帰。席番号・モード・チームごとのラウンド数を受け取る。
    std::function<void(uint8_t playerID, GameMode mode, const uint8_t* teamRounds,
        uint32_t graceMs)> onResumeSession;

    /// @brief NetSim の設定をサーバーへ送る（デバッグ用）。下りはサーバー→クライアント、
    ///        上りはクライアント→サーバーで、それぞれ自分の向きにしか掛からない。
    void SendNetSim(uint8_t targetID, bool enabled,
        uint32_t downLatencyMs, uint32_t downJitterMs, uint32_t downLossPct,
        uint32_t upLatencyMs, uint32_t upJitterMs, uint32_t upLossPct);

    double GetBandwidthKBps() const { return bandwidthKBps; }
    double GetPktPerSec() const { return pktPerSec; }

    std::function<void(const MapDataPacket&)> onMapData;
    void SendMapSelect(uint8_t patternID);

    /// @brief 回線とフレームの数字。項目は VALORANT の Settings > Video > Stats と同じ（H2）。
    ///        試合の状態が届くたびと、毎フレームの Update で更新する
    struct NetStats
    {
        uint32_t rttMs = 0;              ///< Network RTT：ENet の往復時間
        double   rttJitterMs = 0.0;      ///< Network RTT Jitter：ENet が測る往復時間のばらつき
        double   arrivalJitterMs = 0.0;  ///< 試合の状態の届き方の揺れ（RFC 3550 の式）。--netlog だけに出す
        double   inLossPct = 0.0;        ///< Incoming Packet Loss：直近の連番の抜け
        double   outLossPct = 0.0;       ///< Outgoing Packet Loss：サーバーが数えて送ってくる
        double   clientFps = 0.0;        ///< Client FPS：1秒に Update が呼ばれた回数（毎フレーム1回呼ばれる）
        double   serverTickRate = 0.0;   ///< Server Tick Rate：届いた試合の状態の serverTick が1秒に進んだ数
        uint32_t atdDelayMs = 0;         ///< Fairness Delay：ATD が自分に足している遅延
        double   stateAgeMs = 0.0;       ///< 最後に試合の状態が届いてからの時間
        bool     encrypted = false;      ///< Encryption：ゲームサーバーとの握手が済み、暗号化して通信している（S）
        bool     valid = false;          ///< この接続で試合の状態をまだ受け取っていなければ false

        /// @brief Packet Loss：行きと帰りの平均
        double PacketLossPct() const { return (inLossPct + outLossPct) * 0.5; }
    };
    NetStats GetNetStats() const;

    /// @brief 回線の数字を1秒ごとに CSV へ書く（起動の引数 --netlog。中継と UDP の比べっこ用）
    void SetNetLog(const std::string& path);

    /// @brief 試合のパケットを記録する（起動の引数 --record=名前。タイトルの背景で流す試合を撮る）
    void SetDemoRecord(const std::string& name) { demo.SetBase(name); }

    /// @brief 試験用：ゲームサーバーとの UDP の口を作り直す（NAT の外向きのポートが変わったまね。N3 の引っ越しを確かめる）
    void DevRebindSocket();


private:
    /**
     * @brief パケットを信頼性付き／なしで送信する。
     * @param data     送信データ
     * @param size     データサイズ
     * @param reliable true: 信頼性あり（TCP 相当）
     */
    void SendRaw(const void* data, size_t size, bool reliable = true);

    /**
     * @brief 受信パケットをパケット種別に応じてコールバックへ転送する。
     * @param data パケットデータ先頭
     * @param size パケットサイズ
     */
    void DispatchPacket(const uint8_t* data, size_t size);
    /// @brief 握手の前に届いたパケット。握手2なら署名を確かめて鍵を作り、JoinSession を送る。
    ///        ほかに受けるのは、版違いを伝える MatchCancelled（暗号化されていない）だけ
    void HandleHello(const uint8_t* data, size_t size);
    /// @brief 届いた試合の状態から、揺れ・下りのロス・Server Tick Rate を更新する
    void UpdateNetStats(const GameStatePacket& p);
    /// @brief 接続し直したら測り直す（連番も tick も続きではなくなる）
    void ResetNetStats();
    /// @brief 回線とフレームの数字をサーバーへ送る（版6、1秒ごと。管理ページに出る）
    void SendClientStats();
    /// @brief 接続が切れた（ENet の切断か、引っ越しが3秒で済まなかった）。GameScene が A2 の再接続へ進む
    void OnConnectionLost();
    /// @brief ENet が読む前に、引っ越し（N3）の問いを抜き出して答える
    static int ENET_CALLBACK Intercept(ENetHost* host, ENetEvent* event);


    ENetHost* host = nullptr; ///< ゲームサーバーとの通信用ホスト
    ENetHost* matchHost = nullptr; ///< マッチメイキング用一時ホスト
    ENetPeer* peer = nullptr; ///< サーバーへのピア接続
    bool      connected = false;   ///< 接続中フラグ
    SecureChannel channel;         ///< ゲームサーバーとの暗号化（S）。接続ごとに握手し直す
    MigrateClient migrate;         ///< 外向きの住所が変わったときの引っ越し（N3）。試合が始まったら鍵と席を覚える
    uint32_t      bridgeOpens = 0; ///< 前に見た、中継の WebSocket を開いた回数（増えたら引っ越しで知らせる）
    bool          relayReopenAsked = false;   ///< 今の引っ越しで、もう中継の開き直しを頼んだ（A3。1つの止まりで1回）
    bool          trustDevKey = false; ///< 開発用の鍵を信じてよいか（本当のゲームサーバーが 127.x のときだけ。中継の橋では決めない）

    uint64_t    joinSessionID = 0;   ///< MatchFound で受け取ったセッション（64bit）
    bool        leaveOnJoin = false; ///< 次の JoinSession で「戻らずに抜ける」を伝える（版7）
    uint8_t     joinToken[SESSION_TOKEN_BYTES] = {};   ///< 同スロットの鍵
    std::string gameHost;            ///< 繋ぐゲームサーバーの住所（繋ぎ直しもここへ）
    uint16_t    gamePort = 0;        ///< 同じくポート

    double bwBytesAccum = 0; int pktAccum = 0; double bwWindowStartMs = 0;
    double bandwidthKBps = 0; double pktPerSec = 0;
    int    frameAccum = 0;           ///< 1秒の窓の中で Update が呼ばれた回数
    double clientFps = 0.0;

    // --- 回線の状態（H、H2） ---
    bool     statValid = false;
    double   statLastRecvMs = 0.0;   ///< 揺れの基準：前に数えた試合の状態が届いた時刻
    uint32_t statLastTick = 0;       ///< 同じく、その serverTick
    double   statLastStateMs = 0.0;  ///< 最後に試合の状態が届いた時刻（古い tick のものも含む）
    double   statJitterMs = 0.0;
    uint32_t statLastSeq = 0;
    int      statRecv = 0;           ///< 窓の中で届いた数
    int      statLost = 0;           ///< 窓の中で抜けた数
    double   statLossPct = 0.0;
    uint8_t  statOutLossPct = 0;
    uint32_t statAtdMs = 0;
    uint32_t statTickSum = 0;        ///< Server Tick Rate の窓：続けて届いた間に進んだ tick
    double   statTickTimeMs = 0.0;   ///< 同じく、その間の時間
    double   statTickRate = 0.0;
    /// @brief 届く間隔がこれより空いたら、揺れとして数えずに基準を取り直す。
    ///        ラウンドの合間と切断の猶予の間は、サーバーが試合の状態を送らず tick も進めないので、
    ///        明けた後の1つ目を揺れに数えると数秒分の揺れになってしまう
    static constexpr double JITTER_GAP_MS = 250.0;
    static constexpr int    LOSS_WINDOW = 60;   ///< 下りのロスを数える連番の数（約1秒）

    // --- --netlog だけに出す、止まりの見分け（N2b の比べっこ） ---
    // TCP の中継では、落ちたパケットを送り直し終えるまで後ろも止まり、明けたらまとめて届く。
    // 揺れは JITTER_GAP_MS を超えた間隔を数えないので、この止まりは揺れに出ない。そこで別に数える
    double   netGapMaxMs = 0.0;      ///< この1秒で、試合の状態が届く間隔のいちばん長いもの（合間も切らずに数える）
    int      netBurstRun = 0;        ///< 今、ほぼ同時に続けて届いている数
    int      netBurstMax = 0;        ///< この1秒で、ほぼ同時に続けて届いた数のいちばん多いもの
    static constexpr double BURST_SAME_MS = 2.0;   ///< 届いた間隔がこれより短ければ「まとめて届いた」と数える

    std::ofstream netLog;            ///< --netlog の書き出し先
    double        netLogStartMs = 0.0;

    DemoRecorder  demo;              ///< --record の記録
};

