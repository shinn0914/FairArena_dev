#!/bin/bash
# EC2 の今の様子。見るだけで、何も変えない。
#   tools/ec2_status.ps1 と、デプロイの最後（remote_deploy.sh）から呼ぶ

echo '  サービス              状態          自動起動  メモ'
show() {
    local u=$1 st en note=''
    st=$(systemctl is-active "$u" 2>/dev/null)
    en=$(systemctl is-enabled "$u" 2>/dev/null)
    if [ "$st" = deactivating ]; then
        # 停止の合図を受けて、試合の終わりを待っている
        note="停止中 $(sudo journalctl -u "$u" -n 100 --no-pager -o cat | grep -o '残り [0-9]* 試合' | tail -n 1)"
    fi
    printf '  %-21s %-13s %-9s %s\n' "$u" "$st" "$en" "$note"
}
show matchmakingserver
show lobbyserver
show relayserver
# ゲームサーバーは、systemd が知っているもの（動いている・止めた・自動起動に入っている）を全部出す
for u in $( (systemctl list-units 'gameserver@*' --all --no-legend --plain; \
             systemctl list-unit-files 'gameserver@*' --no-legend) | awk '{print $1}' | grep -v '@\.service' | sort -u); do
    show "${u%.service}"
done

echo '== 待ち受け（7777 と 7780 は出なければよい）'
sudo ss -H -ulpn | grep -E ':(7777|7778|78[0-9]{2}|3478|3479)\s'
sudo ss -H -tlpn | grep -E ':(7780|7790)\s'

echo '== マッチメイカーの集計（最新）'
sudo journalctl -u matchmakingserver -n 300 --no-pager -o cat | grep 'MMSTAT' | tail -n 1

echo '== 受付停止の印'
if [ -e ~/MatchMakingServer/maintenance.flag ]; then
    echo '  あり（新しいプレイヤーを断っている。tools\ec2_maintenance.ps1 -Off で外す）'
else
    echo '  なし'
fi
exit 0
