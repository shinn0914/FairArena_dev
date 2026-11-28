#!/bin/bash
# B2-0（P-2c）：PostgreSQL の控えを S3 へ送り始める。tools/setup_postgres_ec2.ps1 -Backup <バケット名> が呼ぶ。何度動かしてもよい。
#   bash ~/deploy/postgres/setup_backup.sh <バケット名>
# ・WAL を1つずつ（少なくとも5分ごと）zstd で縮めて s3://<バケット>/wal/ へ（archive_command）
# ・毎日 04:30（日本時間）ごろ、ベースバックアップを s3://<バケット>/base/ へ（pg-base-backup.timer）
# ・EC2 のロールはそのバケットに書く・読むだけで、消せない。古い物は S3 のライフサイクルが 14日で消す
# ・PostgreSQL を1回起こし直す（数秒。ランクサーバーはつなぎ直す。試合には関係ない）
set -euo pipefail

# root で動かし直す（/etc と systemd と PostgreSQL の設定を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

HERE=$(cd "$(dirname "$0")" && pwd)
cd /
BUCKET=${1:?バケット名を指定してください}
LIB=/usr/local/libexec/fairarena
PGDATA=$(systemctl show -p Environment --value postgresql | tr ' ' '\n' | sed -n 's/^PGDATA=//p')
PGDATA=${PGDATA:-/var/lib/pgsql/data}

echo '== 道具と設定'
install -d -m 755 /etc/fairarena "$LIB"
printf 'BACKUP_BUCKET=%s\nexport AWS_REGION=ap-northeast-1\n' "$BUCKET" > /etc/fairarena/backup.env
chmod 644 /etc/fairarena/backup.env
for f in pg-archive-wal pg-fetch-wal pg-base-backup pg-restore-drill; do install -m 755 "$HERE/$f" "$LIB/$f"; done

echo '== S3 に書けるか（postgres から）'
PROBE="probe/$(date -u +%Y%m%dT%H%M%SZ)"
if ! echo ok | runuser -u postgres -- bash -c ". /etc/fairarena/backup.env && aws s3 cp --only-show-errors - \"s3://\$BACKUP_BUCKET/$PROBE\""; then
    echo '  書けません。EC2 にロール fairarena-ec2 が付いているか、ポリシーのバケット名が合っているかを確かめてください'
    echo '  PostgreSQL の設定は変えていません'
    exit 1
fi
echo "  書けました（$PROBE。消す権限は無いので、14日で S3 が消す）"

echo '== PostgreSQL（WAL を送る設定と、ベースバックアップの接続）'
if ! cmp -s "$HERE/backup.conf" "$PGDATA/conf.d/backup.conf" || ! cmp -s "$HERE/pg_hba.conf" "$PGDATA/pg_hba.conf"; then
    install -o postgres -g postgres -m 600 "$HERE/backup.conf" "$PGDATA/conf.d/backup.conf"
    install -o postgres -g postgres -m 600 "$HERE/pg_hba.conf" "$PGDATA/pg_hba.conf"
    systemctl restart postgresql
else
    echo '  変わっていないので、起こし直さない（道具だけ入れ直した）'
fi

echo '== 毎日のベースバックアップ（04:30 日本時間ごろ）'
for f in pg-base-backup.service pg-base-backup.timer; do tr -d '\r' < "$HERE/$f" > "/etc/systemd/system/$f"; done
systemctl daemon-reload
systemctl enable --quiet --now pg-base-backup.timer
systemctl list-timers pg-base-backup.timer --no-pager | sed -n 2p | sed 's/^/  次: /'

echo '== 1回目のベースバックアップ'
systemctl start pg-base-backup.service
journalctl -u pg-base-backup -n 1 --no-pager -o cat | sed 's/^/  /'

echo '== WAL が送れているか'
runuser -u postgres -- psql -X -q -At -c 'SELECT pg_switch_wal()' > /dev/null
sleep 5
runuser -u postgres -- psql -X -At -F ' ' -c "SELECT '  送った数', archived_count, '最後', last_archived_wal, '失敗', failed_count FROM pg_stat_archiver"
aws s3 ls "s3://$BUCKET/wal/" | tail -n 3 | sed 's/^/  /'
echo
echo '次に：.\tools\setup_postgres_ec2.ps1 -RestoreDrill で、戻す練習'