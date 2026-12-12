#!/bin/bash
# EC2 に 1GB のスワップファイルを足す（2026-12-13、ランクサーバーのデプロイ中に EC2 ごと固まったため）。
#   bash ~/deploy/setup_swap.sh
# 何度動かしてもよい（もうあれば、足りない所だけ足す）:
# ・t3.micro はメモリ 912MB。ランクサーバーと自己試験のビルドで g++ が 530MB ほど使い、日がたって空きが減ると足りなくなる。
#   スワップが無いと OOM killer も動かないまま、ssh も 443 も返事をしない形で固まる
# ・/swapfile（1GB・root だけ読める）を作って使い始め、/etc/fstab に足して再起動しても付いたままにする
# ・vm.swappiness を 10 にして、普段は使わない（ゲームサーバーが遅くならないように）。ビルドのときの逃げ場
# ・ディスクは xfs なので、fallocate ではなく dd で作る
set -euo pipefail

# root で動かし直す（/etc と /swapfile を触るため）
if [ "$(id -u)" != 0 ]; then exec sudo bash "$0" "$@"; fi

SWAP=/swapfile
SIZE_MB=1024

if [ ! -f "$SWAP" ]; then
    echo "== $SWAP を作る（${SIZE_MB}MB）"
    dd if=/dev/zero of="$SWAP" bs=1M count="$SIZE_MB" status=progress
    chmod 600 "$SWAP"
    mkswap "$SWAP"
fi
if ! swapon --show=NAME --noheadings | grep -qx "$SWAP"; then
    swapon "$SWAP"
fi
if ! grep -q "^$SWAP " /etc/fstab; then
    echo "$SWAP none swap defaults 0 0" >> /etc/fstab
fi
echo 'vm.swappiness=10' > /etc/sysctl.d/90-fairarena-swap.conf
sysctl -q -p /etc/sysctl.d/90-fairarena-swap.conf

echo '== 今の様子'
swapon --show
free -m
echo "swappiness=$(cat /proc/sys/vm/swappiness)"
