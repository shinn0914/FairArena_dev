/**
 * @file RelayRoute.h
 * @brief ロビーとゲームサーバーへ、UDP で直接つなぐか、443番の中継（N2b）を通すかを決める。
 *        中継のときは、ENet のつなぐ先を手元の中継の橋（127.0.0.1 の口、Net/RelayBridge.h）に差し替える。
 *        開発用の署名の鍵を信じてよいかは、差し替える前の本当のサーバーの住所で決める
 *        （橋は 127.0.0.1 なので、つなぐ先で決めると本番のサーバーでも開発用の鍵を信じてしまう）。
 *        N2b の 2a では、起動の引数 --force-relay のときだけ中継を使う（自動の切り替えは 2b）。
 */
#pragma once
#include <enet/enet.h>
#include <cstdint>
#include <string>

namespace RelayRoute
{
    /// @brief 起動の引数から。forceRelay＝いつも中継、proxy＝"host:port" のプロキシだけを通す（空なら Windows の設定）
    void Configure(bool forceRelay, const std::string& proxy);

    /// @brief 中継を使うか
    bool UseRelay();

    /**
     * @brief host:port（本当のサーバー）へつなぐときの ENet の住所を決める。
     *        中継のときは、中継が開くまで最大5秒待つ（開かなければ false）。
     * @param out          ENet がつなぐ住所（直接ならサーバー、中継なら手元の橋）
     * @param trustDevKey  開発用の鍵を信じてよいか（本当のサーバーが 127.x のときだけ true）
     */
    bool Resolve(const std::string& host, uint16_t port, ENetAddress& out, bool& trustDevKey);

    /// @brief 中継の橋を止める（終了の前に）
    void Shutdown();
}