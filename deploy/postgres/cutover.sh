#!/bin/bash
# B2-0：ランクサーバーを SQLite から PostgreSQL に切り替える（1回だけ）。tools/setup_postgres_ec2.ps1 -Cutover が呼ぶ。
#   bash ~/deploy/postgres/cutover.sh
# 先に済ませておくこと：
#   ・setup_postgres.sh（PostgreSQL・DB の利用者・fairrank）
#   ・deploy_ec2.ps1 -Target Rank（新しいランクサーバーのビルドと自己試験。まだ移していないので入れ替わらず、
#     ~/RankServer に RankServer.new と web.new が残っている）
# ・止めてから移す。試合はそのまま続く（各サーバーは、ランクサーバーにつながらない間の数字を捨てて動き続ける）
# ・途中で失敗したら、古いランクサーバー（SQLite）を起こし直す。PostgreSQL には何も残らない（全部を1つのトランザクションで入れる）
# ・SQLite の DB（~/RankServer/data/rank.db）は消さずに残す
set -euo pipefail

# root で動かし直す（systemd と /opt を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

HERE=$(cd "$(dirname "$0")" && pwd)
cd /   # postgres や fairrank で動かす命令が、入れないフォルダーにいないように
EC2=/home/ec2-user
RK=/opt/fairarena/rank

if [ -f "$RK/.migrated" ]; then echo 'もう切り替えてあります。何もしていません'; exit 0; fi
if [ ! -x "$EC2/RankServer/RankServer.new" ] || [ ! -d "$EC2/RankServer/web.new" ]; then
    echo '新しいランクサーバーがありません。先に .\tools\deploy_ec2.ps1 -Target Rank を実行してください。何もしていません'
    exit 1
fi
if ! systemctl is-active --quiet postgresql || ! id fairrank > /dev/null 2>&1; then
    echo 'PostgreSQL の準備ができていません。先に .\tools\setup_postgres_ec2.ps1 を実行してください。何もしていません'
    exit 1
fi

# 途中で失敗したら、前の単位（~/RankServer の SQLite の版）のまま起こし直す
trap 'echo "== 失敗したので、古いランクサーバー（SQLite）を起こし直します"; systemctl start rankserver || true' ERR

echo '== 古いランクサーバーを止める'
systemctl stop rankserver

echo '== 新しいランクサーバーを /opt/fairarena/rank に置く'
install -m 755 "$EC2/RankServer/RankServer.new" "$RK/RankServer"
rm -rf "$RK/web"
cp -r "$EC2/RankServer/web.new" "$RK/web"
install -m 755 "$HERE/rank-admin" "$RK/rank-admin"

echo '== PostgreSQL に版5の表を作る（管理者の一覧を出す命令で、表の形を上げる）'
"$RK/rank-admin" --list | sed 's/^/  /'

echo '== SQLite の中身を写して、件数を突き合わせる'
runuser -u ec2-user -- python3 "$HERE/migrate_sqlite.py" "$EC2/RankServer/data/rank.db"

echo '== 新しい単位で起こす'
touch "$RK/.migrated"
trap - ERR
tr -d '\r' < "$EC2/deploy/rankserver.service" > /etc/systemd/system/rankserver.service
systemctl daemon-reload
systemctl start rankserver
ok=0
for _ in $(seq 1 20); do
    if curl -fsS -o /dev/null http://127.0.0.1:8080/admin/api/v1/health; then ok=1; break; fi
    sleep 0.5
done
journalctl -u rankserver -n 6 --no-pager -o cat | sed 's/^/  /'
if ((!ok)); then echo '  ランクサーバーが10秒で応えません。上のログを見てください'; exit 1; fi

echo '== 家から見る用の利用者に見せる物'
runuser -u postgres -- psql -d fairarena -X -q -v ON_ERROR_STOP=1 < "$HERE/view_grants.sql"
rm -f "$EC2/RankServer/RankServer.new"
rm -rf "$EC2/RankServer/web.new"
echo
echo '切り替えました。SQLite の DB は ~/RankServer/data/rank.db に残してあります（確かめてから消してください）'
echo '家から見る用のパスワードを決めるとき: sudo -u postgres psql -c "\password fairarena_view"'
