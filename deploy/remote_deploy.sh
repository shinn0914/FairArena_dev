#!/bin/bash
# EC2 側のデプロイ。tools/deploy_ec2.ps1 がソースと deploy/ を送ってから呼ぶ。
#   bash ~/deploy/remote_deploy.sh <All|Game|Match|Lobby> <ゲームサーバーのポート...>
#   例: bash ~/deploy/remote_deploy.sh All 7800 7801
#
# 全部のビルドが通ってから入れ替える。1つでも失敗したらここで止まり、古いものが動き続ける。
# 各サーバーは 127.0.0.1:7790 で互いに繋ぎ直すので、起動の順番は気にしなくてよい。
set -euo pipefail

TARGET=${1:?対象（All / Game / Match / Lobby）を指定してください}
shift
PORTS=("$@")
GAME=0; MATCH=0; LOBBY=0
case "$TARGET" in
    All)   GAME=1; MATCH=1; LOBBY=1 ;;
    Game)  GAME=1 ;;
    Match) MATCH=1 ;;
    Lobby) LOBBY=1 ;;
    *) echo "知らない対象です: $TARGET"; exit 1 ;;
esac
GAME_UNITS=()
for p in "${PORTS[@]}"; do GAME_UNITS+=("gameserver@$p"); done
if ((GAME)) && ((${#GAME_UNITS[@]} == 0)); then echo 'ゲームサーバーのポートがありません'; exit 1; fi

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

echo '== ビルド'
if ((GAME)); then
    cd ~/GameServer
    g++ -std=c++17 -O2 -I../Shared GameServer.cpp GameSession.cpp ServerPlayer.cpp -o GameServer.new -lenet
fi
if ((MATCH)); then
    cd ~/MatchMakingServer
    g++ -std=c++17 -O2 -I../Shared MatchMakingServer.cpp -o MatchMakingServer.new
fi
if ((LOBBY)); then
    cd ~/LobbyServer
    g++ -std=c++17 -O2 -I../Shared LobbyServer.cpp -o LobbyServer.new -lenet
fi

echo '== systemd の単位'
for f in ~/deploy/*.service; do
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
sudo systemctl enable --quiet matchmakingserver lobbyserver "${GAME_UNITS[@]}"

echo '== 入れ替え'
START=$(date '+%Y-%m-%d %H:%M:%S')
if ((GAME));  then mv -f ~/GameServer/GameServer.new ~/GameServer/GameServer; fi
if ((MATCH)); then mv -f ~/MatchMakingServer/MatchMakingServer.new ~/MatchMakingServer/MatchMakingServer; fi
if ((LOBBY)); then mv -f ~/LobbyServer/LobbyServer.new ~/LobbyServer/LobbyServer; fi
# マッチメイカーを先に起こし直す。S1b より前のマッチメイカーは UDP 7778 を使っているので、
# それを手放してからロビーを起動する
if ((MATCH)); then sudo systemctl restart matchmakingserver; fi
RESTART=()
if ((GAME));  then RESTART+=("${GAME_UNITS[@]}"); fi
if ((LOBBY)); then RESTART+=(lobbyserver); fi
if ((${#RESTART[@]})); then sudo systemctl restart "${RESTART[@]}"; fi
sleep 3

# ここからは見るだけ。何も見つからなくても止めない
set +e
echo '== 状態'
for u in matchmakingserver lobbyserver "${GAME_UNITS[@]}"; do
    printf '  %-20s %s\n' "$u" "$(systemctl is-active "$u")"
done
echo '== 待ち受け（7777 と 7780 は出なければよい）'
sudo ss -H -ulpn | grep -E ':(7777|7778|78[0-9]{2})\s'
sudo ss -H -tlpn | grep -E ':(7780|7790)\s'
echo '== 起動後のログ（毎秒の集計は除く）'
for u in matchmakingserver "${GAME_UNITS[@]}" lobbyserver; do
    echo "-- $u"
    sudo journalctl -u "$u" --since "$START" --no-pager -o cat | grep -v 'STAT\]' | head -n 8
done
exit 0
