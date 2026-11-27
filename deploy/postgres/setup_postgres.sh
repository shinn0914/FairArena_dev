#!/bin/bash
# B2-0：EC2 に PostgreSQL 18 を入れて、ランクサーバー用に設定する。tools/setup_postgres_ec2.ps1 が、このフォルダーを送ってから呼ぶ。
#   bash ~/deploy/postgres/setup_postgres.sh
# 何度動かしてもよい（ある物は作り直さない。設定のファイルは置き直す）。ランクサーバーは止めない（切り替えは cutover.sh）。
# ・TCP では待たない（Unix ソケットだけ）。DB には OS の利用者で確かめて入る（peer。パスワードを置かない）
# ・DB の利用者：fairarena_owner（表を作る）・fairarena_rw（書く）・fairarena_ro（読むだけ）は OS の利用者 fairrank からだけ、
#   fairarena_test（自己試験）は ec2-user からだけ、fairarena_view（家から見る用）はパスワードで
# ・ランクサーバーは専用の OS の利用者 fairrank で、/opt/fairarena/rank から動かす（ファイルは root の物で、書き換えられない）
set -euo pipefail

# root で動かし直す（パッケージと /var/lib/pgsql を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

HERE=$(cd "$(dirname "$0")" && pwd)
cd /   # postgres や fairrank で動かす命令が、入れないフォルダーにいないように
NEED=18.7   # 18.6 の後に直ったサーバーの穴（18.7 で46件）があるので、18.7 より古い版は入れない

echo '== パッケージ'
AVAIL=$(dnf repoquery -q --latest-limit 1 --qf '%{version}' postgresql18-server 2>/dev/null | tail -n 1)
if [ -z "$AVAIL" ] || [ "$(printf '%s\n' "$NEED" "$AVAIL" | sort -V | head -n 1)" != "$NEED" ]; then
    echo "  dnf で入れられる postgresql18-server は ${AVAIL:-無し} です（$NEED 以上が要る）。何もしていません"
    echo '  先に Amazon Linux を新しい版に上げてください: sudo dnf upgrade --releasever=latest'
    exit 1
fi
dnf install -y -q postgresql18-server postgresql18 libpq-devel
echo "  $(rpm -q postgresql18-server)  $(rpm -q libpq-devel)"

echo '== DB の置き場（初めてのときだけ作る）'
PGDATA=$(systemctl show -p Environment --value postgresql | tr ' ' '\n' | sed -n 's/^PGDATA=//p')
PGDATA=${PGDATA:-/var/lib/pgsql/data}
if [ ! -s "$PGDATA/PG_VERSION" ]; then
    # 文字は UTF-8、並べ方は C（手元の Windows と同じ）。WAL の1つのファイルは 1MB（控えを S3 へ送るとき小さくて済む）
    install -d -o postgres -g postgres -m 700 "$PGDATA"
    runuser -u postgres -- initdb -D "$PGDATA" --encoding=UTF8 --locale=C --wal-segsize=1 --auth-local=peer --auth-host=reject
fi
echo "  $PGDATA"

echo '== 設定（fairarena.conf・pg_hba.conf・pg_ident.conf）'
install -d -o postgres -g postgres -m 700 "$PGDATA/conf.d"
install -o postgres -g postgres -m 600 "$HERE/fairarena.conf" "$PGDATA/conf.d/fairarena.conf"
grep -q "^include_dir = 'conf.d'" "$PGDATA/postgresql.conf" || echo "include_dir = 'conf.d'" >> "$PGDATA/postgresql.conf"
for f in pg_hba.conf pg_ident.conf; do
    if [ ! -f "$PGDATA/$f.orig" ]; then cp -p "$PGDATA/$f" "$PGDATA/$f.orig"; fi   # 最初の物は残しておく
    install -o postgres -g postgres -m 600 "$HERE/$f" "$PGDATA/$f"
done
systemctl enable --quiet postgresql
systemctl restart postgresql

echo '== DB の利用者と DB'
runuser -u postgres -- psql -X -q -v ON_ERROR_STOP=1 < "$HERE/roles.sql"

echo '== ランクサーバーの OS の利用者と置き場'
if ! id fairrank > /dev/null 2>&1; then
    useradd --system --user-group --no-create-home --home-dir /opt/fairarena/rank --shell /sbin/nologin fairrank
fi
install -d -o root -g root -m 755 /opt/fairarena /opt/fairarena/rank

echo '== 確かめる'
echo "  fairrank → fairarena_rw: $(runuser -u fairrank -- psql 'dbname=fairarena user=fairarena_rw' -X -At -c 'SELECT current_user')"
echo "  ec2-user → fairarena_test: $(runuser -u ec2-user -- psql 'dbname=fairarena_test user=fairarena_test' -X -At -c 'SELECT current_user')"
if runuser -u ec2-user -- psql 'dbname=fairarena user=fairarena_rw' -X -At -c 'SELECT 1' > /dev/null 2>&1; then
    echo '  ec2-user がランクサーバーの DB に入れてしまいます。pg_hba.conf と pg_ident.conf を確かめてください'
    exit 1
fi
echo '  ec2-user → fairarena_rw: 断られる（よい）'
echo "  TCP の待ち受け: $(ss -ltnp 2>/dev/null | grep -c postgres || true) 個（0 ならよい）"
echo "  PostgreSQL のメモリ（RSS の合計。共有の分を重ねて数えるので多めに出る）: $(ps -C postgres -o rss= | awk '{s += $1} END {printf "%.0f MB", s / 1024}')"
echo
echo '次に：.\tools\deploy_ec2.ps1 -Target Rank でビルドと自己試験 → .\tools\setup_postgres_ec2.ps1 -Cutover で切り替え'
