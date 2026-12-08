#!/bin/bash
# HW4：把 btnled driver、btnapp、device tree 加進 HW3 的 PetaLinux 專案並重新 build
# 用法：在本 repo 根目錄執行 ./scripts/add_to_petalinux.sh [PetaLinux 專案路徑] [新 hdf 所在目錄]
#   例：./scripts/add_to_petalinux.sh ~/hw3_linux ~/hw
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
PROJ=${1:-$HOME/hw3_linux}
HDF_DIR=${2:-}          # 選填：新的 hdf 所在目錄，會先重新匯入硬體

# settings.sh 會把第 1 個參數當成 PetaLinux 安裝路徑，
# 所以 source 前先清空本腳本的參數（否則會把 ~/hw3_linux 當成安裝路徑）
set --
source ~/petalinux/2018.3/settings.sh
cd "$PROJ"

if [ -n "$HDF_DIR" ]; then
    echo "== 匯入新的硬體描述：$HDF_DIR =="
    petalinux-config --get-hw-description="$HDF_DIR" --oldconfig
fi

[ -d project-spec/meta-user/recipes-modules/btnled ] || \
    petalinux-create -t modules --name btnled --enable
[ -d project-spec/meta-user/recipes-apps/btnapp ] || \
    petalinux-create -t apps --template c --name btnapp --enable

cp "$REPO/driver/btnled.c"            project-spec/meta-user/recipes-modules/btnled/files/btnled.c
cp "$REPO/app/btnapp.c"               project-spec/meta-user/recipes-apps/btnapp/files/btnapp.c
cp "$REPO/device-tree/system-user.dtsi" project-spec/meta-user/recipes-bsp/device-tree/files/system-user.dtsi

petalinux-build
petalinux-package --boot --fsbl images/linux/zynq_fsbl.elf \
    --fpga images/linux/system.bit --u-boot --force

echo "== 自動產生的 btnled 節點（確認 reg / interrupts）=="
grep -A8 "btnled_ip" components/plnx_workspace/device-tree/device-tree/pl.dtsi || \
    echo "!! pl.dtsi 找不到 btnled_ip，請確認 Vivado 的 IP 名稱是 btnled_ip_0"

echo "== rootfs 內容檢查 =="
tar tzf images/linux/rootfs.tar.gz | grep -E "btnled.ko|bin/btnapp"
