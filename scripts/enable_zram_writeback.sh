#!/bin/sh
# enable_zram_writeback.sh -- 真·内存扩展：让 ZRAM 的冷页真正落到 eMMC 空闲分区。
#
# 前提：内核已带 CONFIG_ZRAM_WRITEBACK=y（本仓库 CI 的 cbx2_414.config 已开启）。
# 用法：adb push enable_zram_writeback.sh /data/local/tmp/ && adb shell "su -c sh /data/local/tmp/enable_zram_writeback.sh [后端大小MB] [后端文件路径]"
# 默认：2048 MB，放在 /cache（原厂 2.8 GB 几乎全空，不占 /data，不改分区表）
set -e

MB="${1:-2048}"
BACK="${2:-/cache/zram_swap}"

echo "== 检查内核能力 =="
if [ ! -e /sys/block/zram0/backing_dev ]; then
    echo "!! 当前内核没有 zram backing_dev（未开 CONFIG_ZRAM_WRITEBACK）"
    echo "   先刷本仓库 CI 产出的 Image 再运行本脚本"
    exit 1
fi

echo "== 当前状态 =="
free -m || true
cat /proc/swaps || true

echo "== 准备后端文件 ${BACK} (${MB} MB) =="
mkdir -p "$(dirname "$BACK")"
if [ ! -f "$BACK" ]; then
    dd if=/dev/zero of="$BACK" bs=1M count="$MB"
else
    echo "已存在，复用"
fi

echo "== 重建 zram0 =="
swapoff /dev/block/zram0 2>/dev/null || true
echo 1 > /sys/block/zram0/reset
echo "${MB}M" > /sys/block/zram0/disksize
echo "$BACK" > /sys/block/zram0/backing_dev
mkswap /dev/block/zram0
swapon /dev/block/zram0

echo "== 完成 =="
free -m || true
cat /proc/swaps || true

echo
echo "提示：这是冷页置换，不是把闪存当 DRAM。"
echo "     若不想让它写闪存，可随时：su -c 'swapoff /dev/block/zram0; rm -f $BACK'"
