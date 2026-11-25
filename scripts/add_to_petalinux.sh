#!/bin/bash
# HW4：把 btnled driver、btnapp、device tree 加進 HW3 的 PetaLinux 專案並重新 build
# 用法：在本 repo 根目錄執行 ./scripts/add_to_petalinux.sh [PetaLinux 專案路徑]
set -e

REPO=$(cd "$(dirname "$0")/.." && pwd)
PROJ=${1:-$HOME/hw3_linux}

source ~/petalinux/2018.3/settings.sh
cd "$PROJ"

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

echo "== rootfs 內容檢查 =="
tar tzf images/linux/rootfs.tar.gz | grep -E "btnled.ko|bin/btnapp"
