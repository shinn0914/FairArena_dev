#!/bin/bash
# 管理ページの 8443 番と、nginx の状態の口（127.0.0.1:8081）を入れる（管理と検知の段 M2d）。
# tools/setup_admin_ec2.ps1 が、このフォルダーと、管理者の PC の認証局の証明書・CRL（~/admin-ca/）を送ってから呼ぶ。
#   bash ~/deploy/https/setup_admin.sh
# 何度動かしてもよい。機器の証明書を取り消したときも、新しい CRL を送ってもう一度動かす。
# ・nginx の設定は、試験（nginx -t）が通ったときだけ入れる。通らなければ前の設定に戻して止まる
# ・先に setup_https.sh（443 番と Let's Encrypt の証明書）が済んでいること
set -euo pipefail

# root で動かし直す（/etc/nginx を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

HERE=$(cd "$(dirname "$0")" && pwd)
SRC=/home/ec2-user/admin-ca
DEST=/etc/nginx/admin-ca
CONF=/etc/nginx/https.d/admin.conf

echo '== 認証局の証明書と CRL'
for f in ca.crt crl.pem; do
    if [ ! -s "$SRC/$f" ]; then
        echo "  $SRC/$f がありません。管理者の PC で tools\\admin_ca.ps1 -Init を済ませてから、setup_admin_ec2.ps1 を動かしてください"
        exit 1
    fi
done
openssl x509 -in "$SRC/ca.crt" -noout -subject -enddate | sed 's/^/  /'
openssl crl -in "$SRC/crl.pem" -noout -nextupdate | sed 's/^/  /'
# CRL の期限が切れていると、nginx はどの機器も断る。送る前に確かめる
if ! openssl crl -in "$SRC/crl.pem" -noout -nextupdate >/dev/null 2>&1; then echo '  CRL が読めません'; exit 1; fi
next=$(date -d "$(openssl crl -in "$SRC/crl.pem" -noout -nextupdate | cut -d= -f2)" +%s)
if (( next < $(date +%s) )); then
    echo '  CRL の期限が切れています。管理者の PC で tools\admin_ca.ps1 -Crl を動かしてから、もう一度送ってください'
    exit 1
fi
install -d -m 755 "$DEST"
install -m 644 "$SRC/ca.crt" "$DEST/ca.crt"
install -m 644 "$SRC/crl.pem" "$DEST/crl.pem"

echo '== nginx の設定（8443 と 127.0.0.1:8081）'
BACKUP=
if [ -f "$CONF" ]; then BACKUP=$(mktemp); cp "$CONF" "$BACKUP"; fi
tr -d '\r' < "$HERE/nginx-admin.conf" > "$CONF"
if nginx -t 2>&1 | sed 's/^/  /'; then
    systemctl reload nginx
    echo '  nginx を読み直しました'
else
    echo '  nginx の設定の試験が通りませんでした。前の設定に戻します'
    if [ -n "$BACKUP" ]; then cp "$BACKUP" "$CONF"; else rm -f "$CONF"; fi
    exit 1
fi
[ -n "$BACKUP" ] && rm -f "$BACKUP"

echo '== 待ち受け'
sleep 1
ss -H -tlpn | grep -E ':(8443|8081|8080|7791)\s' | sed 's/^/  /' || true
echo '  8443 はセキュリティグループで、管理する場所の IP にだけ開ける（AWS のコンソールで手作業）。8080・7791・8081 は開けない'