#!/bin/bash
# EC2 側のデプロイ。tools/deploy_ec2.ps1 がソースと deploy/ を送ってから呼ぶ。
#   bash ~/deploy/remote_deploy.sh <All|Game|Match|Lobby|Relay|Rank> [--force] [--restart]
#
# ・全部のビルドが通ってから入れ替える。1つでも失敗したらここで止まり、古いものが動き続ける
# ・ゲームサーバーを入れるときは、自己試験（GameServerTests）もビルドして走らせる。通らなければ同じく止まる
# ・ランクサーバーも同じく、自己試験（RankServerTests）が通ってから入れ替える。DB は同じ EC2 の PostgreSQL（deploy/postgres/）。
#   入れる先は /opt/fairarena/rank（root の物）。SQLite から移す前（cutover.sh の前）は入れ替えずに残す
# ・中身が変わっていないサーバーは起こし直さない（並んでいる人や試合に触らない）
# ・ゲームサーバーは2組のポートを交互に使う（青緑デプロイ）。空いている組を新しい版で起動し、
#   マッチメイカーに名乗り出たのを確かめてから、古い組に停止の合図を送る。古い組は新しい試合を
#   受けず、今の試合が終わりしだい自分で止まる（最長15分、gameserver@.service の TimeoutStopSec）
# ・前の入れ替えで止めた組がまだ試合中なら、ここで止まる。--force を付けると、その試合を切って進める
# ・--restart を付けると、中身が変わっていなくても入れ替える（単位の設定を変えたときや、試験のとき）
set -euo pipefail

# ゲームサーバーのポートの2組（セキュリティグループでは UDP 7800〜7805 を開けてある）
SET_A=(7800 7801)
SET_B=(7802 7803)

TARGET=${1:?対象（All / Game / Match / Lobby / Relay / Rank）を指定してください}
FORCE=0; RESTART=0
for a in "${@:2}"; do
    case "$a" in
        --force)   FORCE=1 ;;
        --restart) RESTART=1 ;;
        *) echo "知らない指定です: $a"; exit 1 ;;
    esac
done
GAME=0; MATCH=0; LOBBY=0; RELAY=0; RANK=0
case "$TARGET" in
    All)   GAME=1; MATCH=1; LOBBY=1; RELAY=1; RANK=1 ;;
    Game)  GAME=1 ;;
    Match) MATCH=1 ;;
    Lobby) LOBBY=1 ;;
    Relay) RELAY=1 ;;
    Rank)  RANK=1 ;;    
    *) echo "知らない対象です: $TARGET"; exit 1 ;;
esac

units_of() { local p; for p in "$@"; do printf 'gameserver@%s ' "$p"; done; }
# 組のどれかが動いているか（試合を受けている）
in_use() {
    local p
    for p in "$@"; do
        case "$(systemctl is-active "gameserver@$p" || true)" in active|activating|reloading) return 0 ;; esac
    done
    return 1
}
# 組のどれかが、停止の合図を受けて試合の終わりを待っているか
draining() {
    local p
    for p in "$@"; do
        if [ "$(systemctl is-active "gameserver@$p" || true)" = deactivating ]; then return 0; fi
    done
    return 1
}
# 止まりかけのゲームサーバーが最後に出した「残り N 試合」
remaining() {
    sudo journalctl -u "gameserver@$1" -n 100 --no-pager -o cat | grep -o '残り [0-9]* 試合' | tail -n 1 || true
}
# 実行ファイルの中身が変わったか（今のが無ければ、変わった扱い）。--restart なら、いつも変わった扱い
changed() { ((RESTART)) || ! cmp -s "$1.new" "$1"; }

OLD=(); NEW=()
if ((GAME)); then
    echo '== ゲームサーバーの組'
    if in_use "${SET_A[@]}" && in_use "${SET_B[@]}"; then
        echo "両方の組（${SET_A[*]} と ${SET_B[*]}）が動いていて、どちらが今の組か決められません。"
        echo 'tools\ec2_status.ps1 で様子を見て、要らない方を止めてから、もう一度実行してください'
        exit 1
    elif in_use "${SET_B[@]}"; then OLD=("${SET_B[@]}"); NEW=("${SET_A[@]}")
    elif in_use "${SET_A[@]}"; then OLD=("${SET_A[@]}"); NEW=("${SET_B[@]}")
    else NEW=("${SET_A[@]}")
    fi
    echo "  今の組: ${OLD[*]:-なし}  新しい版を入れる組: ${NEW[*]}"
fi

echo '== 片付け（2回目からは何も起きない）'
# フォルダー分けより前の共有ヘッダーの写し。g++ は自分のフォルダーを先に探すので、
# 残っていると ~/Shared の新しい方より優先されてしまう
rm -f ~/GameServer/{Fixed.h,FixedMath.h,MoveSim.h,WeaponSim.h,NetRand.h,DeterminismTest.h,Hitbox.h,Packets.h}
rm -f ~/MatchMakingServer/{MatchPackets.h,MatchPacketType.h}
# Visual Studio のプロジェクトとビルド結果の写し（EC2 では使わない）
rm -rf ~/GameServer/x64 ~/MatchMakingServer/x64
rm -f ~/GameServer/*.vcxproj* ~/MatchMakingServer/*.vcxproj*
# ファイルに書いていた頃のログ用の設定。今のログは journald に出ている
sudo rm -f /etc/logrotate.d/gameserver

if ((GAME || LOBBY || RANK)); then
    echo '== 暗号化（S）の準備'
    # libsodium（握手と暗号化）。無ければビルドが通らないので、先に分かるようにする
    if ! rpm -q libsodium-devel > /dev/null 2>&1; then
        echo '  libsodium-devel が入っていません。sudo dnf install -y libsodium-devel を実行してから、もう一度実行してください。何も入れ替えていません'
        exit 1
    fi
    # 本番の署名の鍵。無いと開発用の鍵で起動し、どのクライアントもつなげなくなる（ランクサーバーは使わない）
    if ((GAME || LOBBY)) && [ ! -s ~/keys/server_sign.der ]; then
        echo '  本番の署名の鍵（~/keys/server_sign.der）がありません。何も入れ替えていません'
        echo '  作り方: umask 077; mkdir -p ~/keys; openssl genpkey -algorithm ed25519 -outform DER -out ~/keys/server_sign.der'
        exit 1
    fi
    if ((GAME || LOBBY)); then
        echo "  $(rpm -q libsodium-devel)  署名の公開鍵: $(openssl pkey -inform DER -in ~/keys/server_sign.der -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n' | cut -c1-16)…"
    fi
fi

if ((RANK)); then
    echo '== DB（PostgreSQL）の準備'
    # ランクサーバーは libpq でつなぎ、自己試験は fairarena_test の DB を使う。無ければ通らないので、先に分かるようにする
    if ! rpm -q libpq-devel > /dev/null 2>&1 || ! systemctl is-active --quiet postgresql; then
        echo '  PostgreSQL が入っていないか、動いていません。先に .\tools\setup_postgres_ec2.ps1 を実行してください。何も入れ替えていません'
        exit 1
    fi
    echo "  $(rpm -q postgresql18-server)  $(rpm -q libpq-devel)  スワップ $(free -m | awk '/^Swap:/ {print $2}')MB"
fi

# ビルドは g++ がメモリを多く使う（ランクサーバーと自己試験は 530MB ほど。中継も httplib.h を読む）。
# スワップが無いと、日がたって空きが減ったときに EC2 ごと固まる（2026-12-13）。どの対象でも、無ければ止める
if [ -z "$(swapon --show --noheadings)" ]; then
    echo '  スワップがありません。先に bash ~/deploy/setup_swap.sh を実行してください。何も入れ替えていません'
    exit 1
fi

echo '== ビルド'
if ((GAME)); then
    cd ~/GameServer
    g++ -std=c++17 -O2 -I../Shared GameServer.cpp GameSession.cpp ServerPlayer.cpp Rules/RoundRules.cpp Fps/ShotJudge.cpp  Fps/Detector.cpp Replay/ReplayWriter.cpp -o GameServer.new -lenet -lsodium
    # 自己試験（ルール・弾の当たり判定・マップ・暗号化・接続診断・中継・引っ越し・表示の tick）。通らなければここで止まる。まだ何も入れ替えていない
    cd ~/GameServerTests
    g++ -std=c++17 -O2 -I../Shared -I../GameServer main.cpp RulesTests.cpp ShotJudgeTests.cpp MapTests.cpp SecureTests.cpp DiagTests.cpp RelayTests.cpp MigrateTests.cpp TickClockTests.cpp ClientStatsTests.cpp MatchReportTests.cpp DetectorTests.cpp MatchStatsTests.cpp ReplayTests.cpp MoveSimTests.cpp\
        ../GameServer/Rules/RoundRules.cpp ../GameServer/Fps/ShotJudge.cpp ../GameServer/Fps/Detector.cpp ../GameServer/Replay/ReplayWriter.cpp ../GameServer/ServerPlayer.cpp -o GameServerTests -lsodium
    if ! ./GameServerTests; then
        echo '  自己試験が通りませんでした。何も入れ替えていません'
        exit 1
    fi
fi
if ((MATCH)); then
    cd ~/MatchMakingServer
    g++ -std=c++17 -O2 -I../Shared MatchMakingServer.cpp -o MatchMakingServer.new
fi
if ((LOBBY)); then
    cd ~/LobbyServer
    g++ -std=c++17 -O2 -I../Shared LobbyServer.cpp -o LobbyServer.new -lenet -lsodium
fi
if ((RELAY)); then
    # libjuice（STUN の受け口）。リポジトリにある上流のソースを、上流の CMake と同じ指定で静的ライブラリにする
    # （C11 の GNU 拡張・Release・Nettle を使わない・静的）。版は tools/build_libjuice.ps1 で固定している
    cd ~/US_shushoku/thirdparty/libjuice
    rm -rf build && mkdir build
    for f in src/*.c; do
        gcc -std=gnu11 -O2 -pthread -DRELEASE=1 -DUSE_NETTLE=0 -DJUICE_STATIC -DJUICE_EXPORTS -Iinclude/juice \
            -c "$f" -o "build/$(basename "${f%.c}").o"
    done
    ar rcs build/libjuice.a build/*.o
    cd ~/RelayServer
    # 中継の WebSocket は cpp-httplib（ヘッダー1つ）。TLS は nginx が受けるので OpenSSL は使わない
    g++ -std=c++17 -O2 -I../Shared -I../US_shushoku/thirdparty/libjuice/include -I../US_shushoku/thirdparty/httplib RelayServer.cpp \
        ../US_shushoku/thirdparty/libjuice/build/libjuice.a -o RelayServer.new -pthread
fi

if ((RANK)); then
    # ランクサーバー（RankServer）と自己試験。DB は PostgreSQL（dnf の libpq-devel の libpq でつなぐ）。
    # 同じ .o をサーバーと自己試験の両方に使う（t3.micro で json.hpp を2回組み立てない）。
    # json.hpp と httplib.h を読むファイルは g++ が 700MB 近く使う（メモリ 912MB。スワップ 1GB は逃げ場で、普段は使わない）ので、
    # GCC の片付けを早めて 530MB ほどに抑え（少し遅くなる）、ゲームのサーバーより後回しにする（nice）
    TP=~/US_shushoku/thirdparty
    cd ~/RankServer
    mkdir -p build
    RS_CXX=(nice -n 10 g++ -std=c++17 -O2 --param ggc-min-expand=20 --param ggc-min-heapsize=32768)
    RS_INC=(-I../Shared -I"$TP/httplib" -I"$TP/json" -I"$TP/qrcodegen")
    RS_SRC=(AdminAuth Collector Crypto Db DbWorker HostStats HttpApi LineupDb LiveStore MatchApi MatchDb MatchStore MetricsApi MetricsDb NginxStats PlayerApi PlayerAuth Qr ReplayDb Schema)
    echo '  ランクサーバー'
    for f in "${RS_SRC[@]}" RankServer AdminCli; do
        "${RS_CXX[@]}" "${RS_INC[@]}" -c "$f.cpp" -o "build/$f.o"
    done
    "${RS_CXX[@]}" -c "$TP/qrcodegen/qrcodegen.cpp" -o build/qrcodegen.o
    RS_OBJ=()
    for f in "${RS_SRC[@]}"; do RS_OBJ+=("build/$f.o"); done
    RS_OBJ+=(build/qrcodegen.o)
    g++ build/RankServer.o build/AdminCli.o "${RS_OBJ[@]}" -o RankServer.new -lsodium -lpq -pthread
    echo '  ランクサーバーの自己試験（PostgreSQL の fairarena_test を使う）'
    cd ~/RankServerTests
    "${RS_CXX[@]}" "${RS_INC[@]}" -I../RankServer main.cpp DbTests.cpp DbWorkerTests.cpp HttpTests.cpp CryptoTests.cpp \
        AdminTests.cpp MetricsTests.cpp HistoryTests.cpp MatchTests.cpp PlayerTests.cpp LineupTests.cpp ${RS_OBJ[@]/#/../RankServer/} -o RankServerTests -lsodium -lpq -pthread
    if ! ./RankServerTests; then
        echo '  ランクサーバーの自己試験が通りませんでした。何も入れ替えていません'
        exit 1
    fi
fi

# ゲームサーバーを入れ替えるのは、中身が変わったときと、どの組も動いていないときだけ
GS_SWAP=0
if ((GAME)) && { changed ~/GameServer/GameServer || ((${#OLD[@]} == 0)); }; then GS_SWAP=1; fi

# 新しい版を入れる組が、前の入れ替えでまだ試合中。ここで止めれば、まだ何も入れ替えていない
if ((GS_SWAP)) && draining "${NEW[@]}"; then
    if ((FORCE)); then
        echo "  前の入れ替えで止めている組（${NEW[*]}）を、試合ごと止めます（--force）"
        sudo systemctl kill --signal=SIGKILL $(units_of "${NEW[@]}") || true
        sleep 1
    else
        echo "  前の入れ替えで止めている組（${NEW[*]}）が、まだ試合中です:"
        for p in "${NEW[@]}"; do
            if draining "$p"; then echo "    gameserver@$p $(remaining "$p")"; fi
        done
        echo '  試合が終わるのを待つか（最長15分）、-Force を付けて試合を切って進めてください。何も入れ替えていません'
        exit 1
    fi
fi

# リプレイの置き場所（R2）。ゲームサーバー（ec2-user）が書き、ランクサーバー（fairrank）が読んで消す。
# グループ fairreplay で分け合い、フォルダーに setgid を付けて、書いたファイルもそのグループにする
sudo groupadd -f fairreplay
sudo mkdir -p /var/lib/fairarena
sudo install -d -o root -g fairreplay -m 2770 /var/lib/fairarena/replays
# ログ（journald）の上限（RS-3b）。中身が変わったときだけ入れて、journald を起こし直す
if ! tr -d '\r' < ~/deploy/journald-fairarena.conf | cmp -s - /etc/systemd/journald.conf.d/fairarena.conf; then
    sudo mkdir -p /etc/systemd/journald.conf.d
    tr -d '\r' < ~/deploy/journald-fairarena.conf | sudo tee /etc/systemd/journald.conf.d/fairarena.conf > /dev/null
    sudo systemctl restart systemd-journald
    echo 'ログ（journald）の上限を入れ直しました'
fi

echo '== systemd の単位'
for f in ~/deploy/*.service; do
    # ランクサーバーの新しい単位（PostgreSQL・/opt）は、SQLite から移すとき（cutover.sh）に入れる
    if [ "$(basename "$f")" = rankserver.service ] && [ ! -f /opt/fairarena/rank/.migrated ]; then continue; fi
    # Windows で開くと改行が CRLF になることがあるので、CR を落としてから入れる
    tr -d '\r' < "$f" | sudo tee "/etc/systemd/system/$(basename "$f")" > /dev/null
done
# 1つだけだったゲームサーバー（UDP 7777・TCP 7780）は gameserver@<ポート> に置き換えた
if [ -f /etc/systemd/system/gameserver.service ]; then
    sudo systemctl disable --now gameserver.service
    sudo rm -f /etc/systemd/system/gameserver.service
    echo '古い gameserver.service を止めて消しました'
fi
sudo systemctl daemon-reload
sudo systemctl enable --quiet matchmakingserver lobbyserver
if ((RELAY)); then sudo systemctl enable --quiet relayserver; fi
if ((RANK)); then sudo systemctl enable --quiet rankserver; fi

echo '== 入れ替え'
START=$(date '+%Y-%m-%d %H:%M:%S')
MM_SWAP=0; LB_SWAP=0; RL_SWAP=0; RK_SWAP=0
# 前の版は .prev に残す（手で戻すとき用）
swap() { if [ -f "$1" ]; then cp -f "$1" "$1.prev"; fi; mv -f "$1.new" "$1"; }
if ((GS_SWAP)); then swap ~/GameServer/GameServer
elif ((GAME)); then rm -f ~/GameServer/GameServer.new; echo '  ゲームサーバー: 変更なし（入れ替えない）'; fi
if ((MATCH)); then
    if changed ~/MatchMakingServer/MatchMakingServer || ! systemctl is-active --quiet matchmakingserver; then
        swap ~/MatchMakingServer/MatchMakingServer; MM_SWAP=1
    else rm -f ~/MatchMakingServer/MatchMakingServer.new; echo '  マッチメイカー: 変更なし（起こし直さない）'; fi
fi
if ((LOBBY)); then
    if changed ~/LobbyServer/LobbyServer || ! systemctl is-active --quiet lobbyserver; then
        swap ~/LobbyServer/LobbyServer; LB_SWAP=1
    else rm -f ~/LobbyServer/LobbyServer.new; echo '  ロビー: 変更なし（起こし直さない）'; fi
fi
if ((RELAY)); then
    if changed ~/RelayServer/RelayServer || ! systemctl is-active --quiet relayserver; then
        swap ~/RelayServer/RelayServer; RL_SWAP=1
    else rm -f ~/RelayServer/RelayServer.new; echo '  通り道の係: 変更なし（起こし直さない）'; fi
fi
if ((RANK)); then
    RK=/opt/fairarena/rank
    if [ ! -f "$RK/.migrated" ]; then
        # まだ SQLite のまま。ビルドした物は ~/RankServer に残し、切り替え（cutover.sh）で入れる
        echo '  ランクサーバー: まだ SQLite から移していないので、入れ替えずに残しました（RankServer.new と web.new）'
        echo '  次に .\tools\setup_postgres_ec2.ps1 -Cutover で切り替えてください'
    else
        # 管理ページのファイルは、起こし直さずに入れ替わる（ランクサーバーは毎回ファイルを読む）。置き場は root の物
        sudo rm -rf "$RK/web.prev"
        if [ -d "$RK/web" ]; then sudo mv "$RK/web" "$RK/web.prev"; fi
        sudo cp -r ~/RankServer/web.new "$RK/web"
        rm -rf ~/RankServer/web.new
        tr -d '\r' < ~/deploy/postgres/rank-admin | sudo tee "$RK/rank-admin" > /dev/null
        sudo chmod 755 "$RK/rank-admin"
        # 確かめ待ちのリプレイを S3 にも置く（R2c、RS-2b）。控えのバケットの設定（setup_backup.sh）があるときだけ
        if [ -f /etc/fairarena/backup.env ]; then
            sudo install -d -m 755 /usr/local/libexec/fairarena
            sudo install -m 755 ~/deploy/postgres/replay-to-s3 /usr/local/libexec/fairarena/replay-to-s3
            for f in replay-to-s3.service replay-to-s3.timer; do
                tr -d '\r' < ~/deploy/postgres/$f | sudo tee "/etc/systemd/system/$f" > /dev/null
            done
            sudo systemctl daemon-reload
            sudo systemctl enable --quiet --now replay-to-s3.timer
        fi        
        if ((RESTART)) || ! cmp -s ~/RankServer/RankServer.new "$RK/RankServer" || ! systemctl is-active --quiet rankserver; then
            if [ -f "$RK/RankServer" ]; then sudo cp -f "$RK/RankServer" "$RK/RankServer.prev"; fi
            sudo install -m 755 ~/RankServer/RankServer.new "$RK/RankServer"
            rm -f ~/RankServer/RankServer.new; RK_SWAP=1
        else rm -f ~/RankServer/RankServer.new; echo '  ランクサーバー: 変更なし（起こし直さない。管理ページのファイルは入れ替えた）'; fi
    fi
fi

# マッチメイカーとロビーは止めてもすぐ戻る（券はロビーが出し直し、並んでいた人は繋ぎ直して並び直す）。
# マッチメイカーを先に起こし直す
if ((MM_SWAP)); then sudo systemctl restart matchmakingserver; echo '  マッチメイカーを起こし直しました'; fi
if ((LB_SWAP)); then sudo systemctl restart lobbyserver;       echo '  ロビーを起こし直しました'; fi
# ランクサーバーは止めても試合に関係しない（各サーバーは数字を捨てて動き続け、5秒以内につなぎ直す）
if ((RK_SWAP)); then
    sudo systemctl restart rankserver; echo '  ランクサーバーを起こし直しました'
    # 起動で表の形を上げてから、家から見る用の利用者に見せる物を当て直す（表を足したとき用。何度当てても同じ）
    for _ in $(seq 1 20); do curl -fsS -o /dev/null http://127.0.0.1:8080/admin/api/v1/health && break; sleep 0.5; done
    sudo -u postgres psql -d fairarena -X -q -v ON_ERROR_STOP=1 < ~/deploy/postgres/view_grants.sql \
        || echo '  家から見る用の利用者の権限を当てられませんでした（ランクサーバーは動いています）'
fi
# 通り道の係は、中身が変わったときだけ起こし直す。中継で遊んでいるプレイヤーは切れるが、
# クライアントが中継をつなぎ直し、A2 の再接続で戻る。起動時の自己確認が通ったかを見る
if ((RL_SWAP)); then
    sudo systemctl restart relayserver
    ok=0
    for _ in $(seq 1 20); do
        log=$(sudo journalctl -u relayserver --since "$START" --no-pager -o cat || true)
        if grep -q '自己確認 OK' <<< "$log"; then ok=1; break; fi
        sleep 0.5
    done
    if ((ok)); then echo '  通り道の係を起こし直しました（STUN の自己確認 OK）'
    else echo '  通り道の係の自己確認が通りませんでした:'; tail -n 5 <<< "$log" | sed 's/^/    /'; fi
    echo '  外から STUN を使うには、セキュリティグループで UDP 3478・3479 を開けておくこと'
fi

if ((GS_SWAP)); then
    NEW_UNITS=$(units_of "${NEW[@]}")
    sudo systemctl enable --quiet --now $NEW_UNITS
    echo "  新しい組（${NEW[*]}）を起動しました。マッチメイカーに名乗り出るのを待ちます"
    ok=1
    for p in "${NEW[@]}"; do
        registered=0
        for _ in $(seq 1 40); do
            log=$(sudo journalctl -u "gameserver@$p" --since "$START" --no-pager -o cat || true)
            if grep -q '登録されました' <<< "$log"; then registered=1; break; fi
            if grep -q '断られました' <<< "$log"; then break; fi
            sleep 0.5
        done
        if ((registered == 0)); then
            ok=0
            echo "  gameserver@$p がマッチメイカーに登録されませんでした:"
            grep -v 'STAT\]' <<< "$log" | tail -n 5 | sed 's/^/    /'
        fi
    done
    if ((ok == 0)); then
        sudo systemctl disable --quiet --now $NEW_UNITS
        echo "  新しい組を止めました。今の組（${OLD[*]:-なし}）はそのまま動いています"
        echo '  （ハッシュ違いで断られたときは、シムを変えたのに PROTOCOL_VERSION を上げていない）'
        exit 1
    fi
    if ((${#OLD[@]})); then
        OLD_UNITS=$(units_of "${OLD[@]}")
        sudo systemctl disable --quiet $OLD_UNITS
        sudo systemctl stop --no-block $OLD_UNITS
        echo "  古い組（${OLD[*]}）に停止の合図を送りました。今の試合が終わりしだい止まります（最長15分）"
    fi
fi
sleep 2

# ここからは見るだけ。何も見つからなくても止めない
set +e
echo '== 状態'
bash ~/deploy/remote_status.sh
echo '== 起動後のログ（毎秒の集計は除く）'
SHOW=()
if ((MM_SWAP)); then SHOW+=(matchmakingserver); fi
if ((GS_SWAP)); then for p in "${NEW[@]}"; do SHOW+=("gameserver@$p"); done; fi
if ((LB_SWAP)); then SHOW+=(lobbyserver); fi
if ((RL_SWAP)); then SHOW+=(relayserver); fi
if ((RK_SWAP)); then SHOW+=(rankserver); fi
for u in "${SHOW[@]}"; do
    echo "-- $u"
    sudo journalctl -u "$u" --since "$START" --no-pager -o cat | grep -v 'STAT\]' | head -n 8
done
exit 0
