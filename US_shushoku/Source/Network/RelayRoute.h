/**
 * @file RelayRoute.h
 * @brief ロビーとゲームサーバーへ、UDP で直接つなぐか、443番の中継（N2b）を通すかを決める。
 *        中継のときは、ENet のつなぐ先を手元の中継の橋（127.0.0.1 の口、Net/RelayBridge.h）に差し替える。
 *        開発用の署名の鍵を信じてよいかは、差し替える前の本当のサーバーの住所で決める
 *        （橋は 127.0.0.1 なので、つなぐ先で決めると本番のサーバーでも開発用の鍵を信じてしまう）。
 *        「いつも中継」は起動の引数 --force-relay か、設定画面（ESC）の「通信の経路」。
 *        「自動」では UDP から試し、つながらなければ呼ぶ側（マッチングの画面・試合の画面）が SwitchToRelay を呼ぶ。
 *        切り替えは、起動している間ずっと覚えておく（次の起動ではまた UDP から試す）。
 */
#pragma once
#include <enet/enet.h>
#include <cstdint>
#include <string>

namespace RelayRoute
{
    /// @brief つなぐ相手
    enum class Target { Lobby, Game };

    /// @brief 起動の引数から。forceRelay＝いつも中継、proxy＝"host:port" のプロキシだけを通す（空なら Windows の設定）
    void Configure(bool forceRelay, const std::string& proxy);

    /// @brief 設定画面の「通信の経路」が「いつも中継」か（変えたら呼ぶ。次につなぐときから効く）
    void SetAlwaysRelay(bool always);

    /// @brief いつも中継か（引数か設定）
    bool AlwaysRelay();

    /// @brief その相手へ中継を使うか
    bool UseRelay(Target target);

    /// @brief UDP がつながらなかったので、中継へ切り替える。ロビーなら試合も、Game なら試合だけ
    void SwitchToRelay(Target target);

    /// @brief この起動の間に、自動で中継へ切り替えたか（設定画面の表示用）
    bool Switched();

    /// @brief 中継の橋の最後の失敗（画面に出せる言葉。無ければ空）
    std::string LastError();

    /// @brief --proxy の値（接続診断でも同じプロキシを通す）
    const std::string& ProxyOption();

    /**
     * @brief host:port（本当のサーバー）へつなぐときの ENet の住所を決める。待たずに戻る
     *        （中継が開くまでの間に ENet が送ったものは、橋がためておいて開いたら送る）。
     *        ポートが 7778 ならロビー、それ以外はゲームサーバーとして道を決める。
     * @param out          ENet がつなぐ住所（直接ならサーバー、中継なら手元の橋）
     * @param trustDevKey  開発用の鍵を信じてよいか（本当のサーバーが 127.x のときだけ true）
     */
    bool Resolve(const std::string& host, uint16_t port, ENetAddress& out, bool& trustDevKey);

    /// @brief 試験用（Debug だけ）：直接の UDP が届かない回線のまね。lobby・game・all
    ///        直接つなぐ先を、サーバーの開いていないポートに変える（中継は変えない）
    void SetTestBlockUdp(const std::string& which);

    /// @brief 中継の橋を止める（終了の前に）
    void Shutdown();
    /// @brief 中継の WebSocket を開いた回数（橋が無ければ 0）。増えたら RelayServer の UDP の口が変わったので、
    ///        試合中なら引っ越しで知らせる（N3）
    uint32_t BridgeOpenCount();
    /// @brief 試合が中継を通っていれば、中継の WebSocket を開き直す（N3。試合中に ENet の返事が2秒止まったとき。A3）
    void ReopenBridgeForGame();
}