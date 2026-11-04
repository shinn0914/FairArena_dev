#!/bin/bash
# EC2 に HTTPS（nginx と Let's Encrypt の IP 証明書）を入れる（N2a）。tools/setup_https_ec2.ps1 がこのフォルダーを送ってから呼ぶ。
#   bash ~/deploy/https/setup_https.sh [メールアドレス]
# 何度動かしてもよい（nginx の設定や Certbot の版を変えたら、もう一度動かす）:
# ・nginx と python3.13 が無ければ入れる。Certbot は /opt/certbot の仮想環境に、下で決めた版を入れる
# ・nginx の設定は、試験（nginx -t）が通ったときだけ入れ替える。通らなければ前の設定に戻して止まる
# ・証明書がまだ無ければ、先に Let's Encrypt の試験用のサーバーで確かめてから（--dry-run）本物を取る
# ・取り直しの timer（1日2回）を入れ、取り直しも試験用のサーバーで確かめる
# メールアドレスは Let's Encrypt のアカウントの連絡先（無くてもよい）。
# 動かすと、Let's Encrypt の利用規約（Subscriber Agreement）に同意したことになる。
set -euo pipefail

# root で動かし直す（パッケージ・/etc・証明書を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

IP=35.75.139.198
CERT=fairarena                  # /etc/letsencrypt/live/fairarena/ に置かれる（nginx-https.conf と合わせる）
CERTBOT_VERSION=5.9.0           # IP 証明書を webroot で取れるのは 5.4 から。上げるときはここを変えて動かし直す
WEBROOT=/var/www/acme
HERE=$(cd "$(dirname "$0")" && pwd)
EMAIL=${1:-}

echo '== パッケージ'
dnf install -y -q nginx python3.13 python3.13-pip-wheel
rpm -q nginx python3.13

echo "== Certbot $CERTBOT_VERSION"
if [ "$(/opt/certbot/bin/certbot --version 2>/dev/null || true)" != "certbot $CERTBOT_VERSION" ]; then
    [ -x /opt/certbot/bin/python ] || python3.13 -m venv /opt/certbot
    /opt/certbot/bin/pip install -q --upgrade pip
    /opt/certbot/bin/pip install -q "certbot==$CERTBOT_VERSION"
fi
/opt/certbot/bin/certbot --version

# Certbot が使う部品（cryptography など）に、知られた脆弱性が無いか。使い捨ての仮想環境で調べ、見つかっても止めない
echo '== Certbot の部品の脆弱性（pip-audit）'
AUDIT=$(mktemp -d)
python3.13 -m venv "$AUDIT/venv"
"$AUDIT/venv/bin/pip" install -q pip-audit
/opt/certbot/bin/pip freeze > "$AUDIT/requirements.txt"
"$AUDIT/venv/bin/pip-audit" --disable-pip --no-deps -r "$AUDIT/requirements.txt" \
    || echo '  ↑ 脆弱性のある部品があります。直った版が出ていれば /opt/certbot/bin/pip install -U <部品> で上げてください'
rm -rf "$AUDIT"

# nginx の設定を入れる。443 の server は証明書があるときだけ置く。試験が通らなければ前の設定に戻して止まる
apply_nginx() {
    local backup
    backup=$(mktemp -d)
    mkdir -p "$WEBROOT" /etc/nginx/https.d
    # 入っていた設定は、初めの1回だけ控える（nginx.conf.orig）
    [ -e /etc/nginx/nginx.conf.orig ] || cp -a /etc/nginx/nginx.conf /etc/nginx/nginx.conf.orig
    cp -a /etc/nginx/nginx.conf /etc/nginx/https.d "$backup/"
    # Windows で開くと改行が CRLF になることがあるので、CR を落としてから入れる
    tr -d '\r' < "$HERE/nginx.conf" > /etc/nginx/nginx.conf
    if [ -e "/etc/letsencrypt/live/$CERT/fullchain.pem" ]; then
        tr -d '\r' < "$HERE/nginx-https.conf" > /etc/nginx/https.d/fairarena.conf
    fi
    if ! nginx -t -q; then
        cp -a "$backup/nginx.conf" /etc/nginx/nginx.conf
        rm -rf /etc/nginx/https.d && cp -a "$backup/https.d" /etc/nginx/https.d
        rm -rf "$backup"
        echo '  nginx の設定の試験が通りません。前の設定に戻しました'
        exit 1
    fi
    rm -rf "$backup"
    systemctl enable --quiet nginx
    systemctl reload-or-restart nginx
    echo "  入れました（443: $(ls /etc/nginx/https.d/*.conf >/dev/null 2>&1 && echo あり || echo 証明書を取ってから)）"
}

echo '== nginx の設定'
apply_nginx

echo '== 証明書'
if [ -e "/etc/letsencrypt/live/$CERT/fullchain.pem" ]; then
    echo '  もうあります（取り直しは timer に任せる）'
else
    ACCOUNT=(--agree-tos --no-eff-email)
    if [ -n "$EMAIL" ]; then ACCOUNT+=(--email "$EMAIL"); else ACCOUNT+=(--register-unsafely-without-email); fi
    # IP 証明書は shortlived（160 時間）しか無い。ほかの種類に落ちて取れたことにならないよう required にする
    ISSUE=(certonly --non-interactive "${ACCOUNT[@]}" --webroot -w "$WEBROOT" --ip-address "$IP"
           --cert-name "$CERT" --required-profile shortlived --deploy-hook 'systemctl reload nginx')
    echo '  試験用のサーバー（staging）で確かめます（証明書は保存しない）'
    /opt/certbot/bin/certbot "${ISSUE[@]}" --dry-run
    echo '  本物を取ります'
    /opt/certbot/bin/certbot "${ISSUE[@]}"
    echo '== nginx の設定（443 を足す）'
    apply_nginx
fi

echo '== 取り直しの timer'
for f in certbot-renew.service certbot-renew.timer; do
    tr -d '\r' < "$HERE/$f" > "/etc/systemd/system/$f"
done
systemctl daemon-reload
systemctl enable --now --quiet certbot-renew.timer
echo '  取り直しを試験用のサーバーで確かめます（本物の証明書は変えない）'
/opt/certbot/bin/certbot renew --dry-run --no-random-sleep-on-renew

echo '== 確かめ'
curl -sS -o /dev/null -w '  http://  → %{http_code} %{redirect_url}\n' http://127.0.0.1/
# 127.0.0.1 につなぎ、証明書は 35.75.139.198 の名前で確かめる
curl -sS --connect-to "$IP:443:127.0.0.1:443" "https://$IP/" | sed 's/^/  https:\/\/ → /'
echo "  証明書の期限: $(openssl x509 -noout -enddate -in "/etc/letsencrypt/live/$CERT/cert.pem" | cut -d= -f2)"
systemctl list-timers certbot-renew.timer --no-pager | sed -n 2p | sed 's/^/  次の取り直しの確認: /'