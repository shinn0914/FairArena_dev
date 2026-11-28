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
show rankserver
show postgresql
show pg-base-backup.timer
show nginx
show certbot-renew.timer
# ゲームサーバーは、systemd が知っているもの（動いている・止めた・自動起動に入っている）を全部出す
for u in $( (systemctl list-units 'gameserver@*' --all --no-legend --plain; \
             systemctl list-unit-files 'gameserver@*' --no-legend) | awk '{print $1}' | grep -v '@\.service' | sort -u); do
    show "${u%.service}"
done

echo '== 待ち受け（7777 と 7780 は出なければよい）'
sudo ss -H -ulpn | grep -E ':(7777|7778|78[0-9]{2}|3478|3479)\s'
sudo ss -H -tlpn | grep -E ':(7780|7790|7791|7810|8080|8081|80|443|8443)\s'

echo '== HTTPS の証明書'
# nginx が実際に出している証明書を読む（取り直したのに読み直していない、も分かる）
end=$(timeout 5 openssl s_client -connect 127.0.0.1:443 </dev/null 2>/dev/null | openssl x509 -noout -enddate 2>/dev/null | cut -d= -f2)
if [ -n "$end" ]; then
    left=$(( ($(date -d "$end" +%s) - $(date +%s)) / 3600 ))
    # ふつうは残り50時間ほどで取り直す。それより少なければ、取り直しがうまくいっていない
    if ((left < 36)); then warn='  ← 取り直しが止まっていないか、sudo journalctl -u certbot-renew を見てください'; else warn=''; fi
    echo "  残り ${left} 時間（${end}）${warn}"
else
    echo '  443 から読めません（まだ取っていないか、nginx が止まっている）'
fi

echo '== DB の控え（S3）'
if [ -f /etc/fairarena/backup.env ]; then
    # 失敗の数が増えていたら、WAL が EC2 に溜まっていく（送れるようになれば、PostgreSQL が自分で送り直す）
    (cd / && sudo -u postgres psql -X -At -F ' ' -c "SELECT '  WAL 送った', archived_count, '最後',
        coalesce(to_char(last_archived_time AT TIME ZONE 'Asia/Tokyo', 'MM-DD HH24:MI'), '-'), '失敗', failed_count,
        coalesce(to_char(last_failed_time AT TIME ZONE 'Asia/Tokyo', 'MM-DD HH24:MI'), '') FROM pg_stat_archiver")
    echo "  ベースバックアップ: $(sudo journalctl -u pg-base-backup -n 50 --no-pager -o cat | grep -o 'base/[0-9TZ]*\.tar\.zst' | tail -n 1)"
else
    echo '  まだ入れていません（tools\setup_postgres_ec2.ps1 -Backup <バケット名>）'
fi

echo '== マッチメイカーの集計（最新）'
sudo journalctl -u matchmakingserver -n 300 --no-pager -o cat | grep 'MMSTAT' | tail -n 1

echo '== 受付停止の印'
if [ -e ~/MatchMakingServer/maintenance.flag ]; then
    echo '  あり（新しいプレイヤーを断っている。tools\ec2_maintenance.ps1 -Off で外す）'
else
    echo '  なし'
fi
exit 0
