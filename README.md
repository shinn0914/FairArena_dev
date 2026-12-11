# FAIR ARENA

C++ と DirectX 11 で作ったオンライン対戦 FPS と、それを動かす専用サーバー一式です。
サーバーは AWS EC2 の上で動かしています。当たり判定・HP・勝敗はすべてサーバーが決める、権威サーバーの構成です。

- 個人制作（2026年6月〜）
- クライアント：Windows（DirectX 11）
- サーバー：Amazon Linux 2023（EC2 t3.micro 1台）

## 遊べるモード

| モード | 人数 | 勝ち方 |
| --- | --- | --- |
| 1対1 | 2人 | 5ラウンド先取 |
| 2対2 | 4人（2チーム） | 5ラウンド先取 |
| 4人個人戦 | 4人 | 3ラウンド先取 |

どのモードも、引き分けが続いても9ラウンドで終わります。
アカウントを作ってログインすると、モードごとに段位が付きます。倒れている間はほかの人の画面を観戦できます。

## 操作

| キー | 動き |
| --- | --- |
| W A S D | 移動 |
| マウス | 視点 |
| 左クリック | 射撃（倒れている間は観戦の切り替え） |
| R | リロード |
| Space | ジャンプ |
| Esc | オプション |

## サーバーの構成

```mermaid
flowchart LR
    C[クライアント]
    subgraph EC2
        L[LobbyServer<br>UDP 7778]
        M[MatchMakingServer<br>TCP 127.0.0.1:7790]
        G[GameServer<br>UDP 7800 / 7801]
        N[nginx<br>HTTPS 443 / 8443]
        R[RankServer<br>127.0.0.1:8080]
        Y[RelayServer<br>STUN UDP 3478 / 3479<br>WebSocket 127.0.0.1:7810]
        P[(PostgreSQL 18)]
    end
    S3[(S3<br>バックアップ)]

    C -- 並ぶ --> L
    L -- 組み合わせを頼む --> M
    G -- 空きを知らせる --> M
    C -- 試合（UDP・暗号化） --> G
    C -- アカウント /api --> N
    C -- UDP が通らない回線 /relay --> N
    N --> R
    N --> Y
    Y --> G
    C -- NAT の診断 --> Y
    G -- 結果・計測 7791 --> R
    R --> P
    P --> S3
```

| サーバー | 役目 |
| --- | --- |
| LobbyServer | クライアントの入口。参加券（ランクサーバーが署名したもの）を確かめて、マッチメイカーに並ばせる |
| MatchMakingServer | モードごとに組み合わせを作り、空いているゲームサーバーに割り当てる。外には開いていない |
| GameServer | 試合を動かす。1プロセス1ポートで、systemd のテンプレート（`gameserver@.service`）で2つ立てている |
| RankServer | アカウント・段位・試合の記録。管理ページ（監視・試合・検知・回線）もここから出す |
| RelayServer | STUN の応答と、UDP が通らない回線のための WebSocket の中継 |
| nginx | HTTPS の終端（Let's Encrypt の IP アドレスの証明書）。管理ページ（8443）はクライアント証明書がないと入れない |

## 作ったもの

### 通信（ネットコード）

- 60 tick/s の決定論シミュレーション（Q16.16 の固定小数点）を、クライアントとサーバーで同じコードで動かす（`Shared/Sim`）。送るのは入力だけ
- クライアントの予測と、サーバーの状態が届いたときの巻き戻し
- ラグ補償：クライアントが「どの tick の画面を見て撃ったか」を申告し、サーバーがその時点まで巻き戻して当たりを決める
- Adaptive Time Delay：撃ち合っている相手より回線が速い人へは、送る状態を少し遅らせて、回線の差による有利不利を縮める
- 相手の表示は、届き方の揺れに合わせて補間の遅れを変える
- 暗号化：X25519 の鍵交換と ChaCha20-Poly1305（libsodium）。サーバーは Ed25519 の鍵で署名して、なりすましを防ぐ
- UDP がふさがれた回線（学校のプロキシなど）では、443 番の WebSocket で中継して遊べる。STUN で NAT の種類を診断する
- 回線が切れても猶予の間は試合に戻れる。2対2・4人戦は試合の終わりまで席を残す。NAT のポートが変わっても、つながったまま続く
- 観戦

### チート対策と運用

- 当たり判定・HP・勝敗はサーバーだけが決める
- ありえない入力・時間の改造・古い画面を見ていたという申告などを数え、線を越えた人を試合から外す（`GameServer/Fps/Detector.cpp`）
- 管理ページ：サーバーの状態、試合の記録、検知、回線とログイン、費用の目安（`RankServer/web`）
- systemd での自動起動、PowerShell の台本でのビルドとデプロイ（`tools/deploy_ec2.ps1`）
- PostgreSQL のバックアップを S3 へ
- 負荷試験と改造のまねのためのボット（`LoadTestClient`）

## フォルダー

| フォルダー | 中身 |
| --- | --- |
| `US_shushoku/` | クライアント（`Source/` 以下は機能ごと：App・Scene・Network・World・UI など） |
| `GameServer/` | ゲームサーバー（`Fps/` に当たり判定と検知、`Rules/` に試合の規則） |
| `LobbyServer/` `MatchMakingServer/` `RankServer/` `RelayServer/` | ほかのサーバー |
| `Shared/` | クライアントとサーバーで共有するコード（`Sim/` シミュレーション、`Net/` 通信、`Link/` サーバー同士の通信） |
| `GameServerTests/` `RankServerTests/` | 単体試験 |
| `LoadTestClient/` | ボット |
| `deploy/` | EC2 の設定（systemd・nginx・PostgreSQL）とデプロイの台本 |
| `tools/` | ビルド・デプロイ・証明書の台本（PowerShell） |

## ビルド

**Windows（クライアントと、手元で動かすサーバー）**

- Visual Studio 2022（C++ によるデスクトップ開発）で `US_shushoku.sln` を開き、x64 の Debug か Release でビルドする
- DirectXTK は NuGet（`directxtk_desktop_win10`）から入る
- ENet・assimp・libsodium・libjuice はビルドしたものを `US_shushoku/thirdparty` に入れてある。作り直すときは `tools/build_thirdparty.ps1` などを使う
- クライアントの Release は実行時ライブラリを静的（/MT）にしている。そのための部品（DirectXTK を含む）は `thirdparty` の各部品の `lib/MT` にあり、`tools/build_thirdparty_mt.ps1` で作り直す

**Linux（EC2 のサーバー）**

- g++（C++17）でビルドする。ENet・libsodium・libpq が要る
- `tools/deploy_ec2.ps1` がソースを送り、EC2 の上で `deploy/remote_deploy.sh` がビルドと入れ替えをする

## 手元で動かす

Debug でビルドしてから `bot_test.bat` を実行すると、次のものが立ち上がります。
初めて起動したときは、タイトルの画面でアカウントを作ってください（手元のランクサーバーに作られます）。

- 全部のサーバー（ランクサーバー・マッチメイカー・ゲームサーバー2つ・ロビー）
- 1対1・2対2・4人個人戦の相手をするボット
- 127.0.0.1 につなぐクライアント1つ

手元の管理ページは http://127.0.0.1:8080/admin/ です。

## 音について

- BGM：「Dooo」作曲 table_1（[OpenTracks（旧 DOVA-SYNDROME）](https://opentracks.com/bgm/detail/8940)）
- 試合の効果音：[効果音ラボ](https://soundeffect-lab.info/)
- タイトルの演出の効果音：プログラムで正弦波とノイズから合成（`US_shushoku/Source/Scene/TitleSounds.cpp`）

BGM と効果音ラボの音は、規約で音のファイルだけを配ることが禁止されているため、このリポジトリには入れていません（`US_shushoku/assets/Sound/` は空です）。
BGM は、ダウンロードした曲を `tools/pack_bgm.ps1` で `title_bgm.dat` に変換して置きます。規約に合わせて、そのままでは音のファイルとして開けない形にしています。
音のファイルがなくてもゲームは動きます。

## クレジット

- キャラクターと銃のモデル：[Quaternius](https://quaternius.com/)（CC0）
- フォント：Noto Sans JP（SIL Open Font License 1.1）
- ライブラリ：Dear ImGui・ENet・libsodium・libjuice・cpp-httplib・assimp・DirectXTK・nlohmann/json・Chart.js ほか

ライセンスの全文は [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) にあります。
