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
# リプレイは、ディスクの空きが 1.5GB を切ると書かれなくなり、古い物から消される（Replay::MIN_FREE_BYTES）。
# スワップを作った後も、それより 500MB 多く残るときだけ作る
KEEP_FREE_MB=2048

# 前に途中で止まった作りかけを消す
rm -f "$SWAP.new"
if [ ! -f "$SWAP" ]; then
    FREE_MB=$(df --output=avail -BM / | tail -n 1 | tr -dc '0-9')
    if [ "$FREE_MB" -lt $((SIZE_MB + KEEP_FREE_MB)) ]; then
        echo "ディスクの空きが ${FREE_MB}MB です。$((SIZE_MB + KEEP_FREE_MB))MB 要るので、何も作っていません"
        exit 1
    fi
    echo "== $SWAP を作る（${SIZE_MB}MB）"
    # 別の名前で最後まで作ってから名前を変える（途中で止まっても、作りかけが $SWAP として残らない）
    dd if=/dev/zero of="$SWAP.new" bs=1M count="$SIZE_MB" status=progress
    chmod 600 "$SWAP.new"
    mkswap "$SWAP.new"
    mv "$SWAP.new" "$SWAP"
fi
if ! swapon --show=NAME --noheadings | grep -qx "$SWAP"; then
    swapon "$SWAP"
fi
if ! grep -Eq "^$SWAP[[:space:]]" /etc/fstab; then
    # 最後の行が改行で終わっていなければ、先に改行を足す（前の行につながらないように）
    [ -z "$(tail -c 1 /etc/fstab)" ] || echo >> /etc/fstab
    echo "$SWAP none swap defaults 0 0" >> /etc/fstab
fi
echo 'vm.swappiness=10' > /etc/sysctl.d/90-fairarena-swap.conf
sysctl -q -p /etc/sysctl.d/90-fairarena-swap.conf

echo '== 今の様子'
swapon --show
free -m
df -h /
echo "swappiness=$(cat /proc/sys/vm/swappiness)"
