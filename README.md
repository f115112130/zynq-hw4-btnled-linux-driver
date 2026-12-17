# HW4：把 HW2 的自製 IP 掛到 Linux — Driver Module

> 學號：f115112130　姓名：蔡孟廷

開發板：ego-xz7（Zynq-7000 xc7z020clg484-1）
工具：Vivado 2018.3、PetaLinux 2018.3（Linux 4.14.0-xilinx-v2018.3）、Ubuntu 18.04.6

## 作業要求
- 把 HW2 的 RTL 版硬體（btnled_ip）掛到 Linux
- 寫 **driver module** 並安裝
- 使用者程式 `main()`：**開啟裝置檔 → 讀 / 寫**

## 架構

```
 使用者空間   btnapp (main)
                │ open("/dev/btnled")
                │ read()  ← 阻塞到按鈕中斷，回傳 "次數 按鈕值"
                │ write() → 寫入數字到 LED
 ───────────────┼──────────────────────────────── system call
 Kernel         btnled.ko（platform driver + misc device）
                │ probe：從 device tree 取得 reg / irq → ioremap → request_irq
                │ ISR  ：讀 IRQ_STATUS → 讀 BTN → 寫 1 清除 → wake_up
 ───────────────┼──────────────────────────────── AXI4-Lite (SoC bus)
 PL             btnled_ip_0 @ 0x43C00000 ── irq ─► GIC SPI 61
```

### Device tree
PetaLinux 從 hdf 自動產生（`components/plnx_workspace/device-tree/device-tree/pl.dtsi`）：
```dts
btnled_ip_0: btnled_ip@43c00000 {
    compatible = "xlnx,btnled-ip-1.0";
    interrupt-names = "irq";
    interrupt-parent = <&intc>;
    interrupts = <0 29 4>;          /* SPI 29 = GIC 61（IRQ_F2P[0]），4 = level high */
    reg = <0x43c00000 0x10000>;
};
```
[`device-tree/system-user.dtsi`](device-tree/system-user.dtsi) 覆寫 `compatible = "ego,btnled"`；driver 的 `of_match_table` 兩個名稱都支援。

### 暫存器（與 HW2 相同）
| Offset | 名稱 | 說明 |
|---|---|---|
| 0x00 | LED | RW，8 bit |
| 0x04 | BTN | RO，5 bit（去彈跳後） |
| 0x08 | IRQ_STATUS | 讀 / 寫 1 清除 |
| 0x0C | IRQ_ENABLE | bit0 開中斷 |

## 硬體：PS 設定（ego-xz7）
HW4 沿用 HW2 的 Block Design（Zynq PS + btnled_ip），PS 必須設定成和 ego-xz7 板子一致，否則 FSBL 會在 `ps7_init` 就失敗、板子無法開機（詳見 [HW3 README](https://github.com/f115112130/zynq-hw3-petalinux-sd-boot)）：

| 設定 | 值 |
|---|---|
| Bank 0 I/O Voltage | LVCMOS 3.3V |
| Bank 1 I/O Voltage | **LVCMOS 1.8V** |
| DDR | DDR3，**MT41K256M16 RE-125**，32 bit（1 GB） |
| UART 1 | MIO 48 .. 49，115200（Linux 的 ttyPS0） |
| SD 0 | **MIO 40 .. 45**，Card Detect = MIO 47 |
| Ethernet 0 | MIO 16 .. 27，MDIO = MIO 52 .. 53 |
| 晶振 | 33.333333 MHz |

Vivado 的設定截圖（ZYNQ7 Processing System → MIO Configuration / DDR Configuration）：

| Bank 電壓 | DDR 型號 |
|---|---|
| ![Bank 0 3.3V、Bank 1 1.8V](docs/ps_config/bank_voltage.png) | ![MT41K256M16 RE-125](docs/ps_config/ddr_part.png) |

| SD 0（MIO 40..45） | UART 1（MIO 48..49） |
|---|---|
| ![SD 0](docs/ps_config/sd0.png) | ![UART 1](docs/ps_config/uart1.png) |

| Ethernet 0（MIO 16..27） | Ethernet 0 MDIO（MIO 52..53） |
|---|---|
| ![Enet0](docs/ps_config/enet0_mio.png) | ![MDIO](docs/ps_config/enet0_mdio.png) |

## 檔案
| 檔案 | 說明 |
|---|---|
| [`driver/btnled.c`](driver/btnled.c) | Kernel module：platform driver，建立 `/dev/btnled`（misc device），中斷 + wait queue |
| [`app/btnapp.c`](app/btnapp.c) | 使用者程式：`btnapp` 等按鈕；`btnapp 0xFF` 直接寫 LED；`btnapp 0x0F -w` 先寫 LED 再等按鈕（LED 從 0x0F 往上加） |
| [`device-tree/system-user.dtsi`](device-tree/system-user.dtsi) | 覆寫 btnled_ip_0 節點 |
| [`scripts/add_to_petalinux.sh`](scripts/add_to_petalinux.sh) | 把以上檔案加進 HW3 的 PetaLinux 專案並 build |

### Driver 重點（`btnled.c`）
- `module_platform_driver` + `of_match_table`：kernel 依 device tree 的 `compatible` 自動配對，不用把位址寫死
- `probe()`：`devm_ioremap_resource` 映射 0x43C00000、`platform_get_irq` 取得 Linux IRQ 編號、`devm_request_irq` 註冊 ISR、`misc_register` 自動產生 `/dev/btnled`（不需要 `mknod`），最後才寫 0x0C 開 IP 中斷
- ISR：確認 IRQ_STATUS bit0 → 讀 BTN → **寫 1 到 0x08 清除**（level 觸發一定要清）→ 計數 +1 → `wake_up_interruptible`
- `read()`：`wait_event_interruptible` 阻塞到新的中斷，回傳 `"次數 按鈕值\n"`；支援 `O_NONBLOCK`
- `write()`：`kstrtouint` 解析十進位或 `0x` 十六進位，`iowrite32` 寫到 LED

### App（`btnapp.c`）
```c
int fd = open("/dev/btnled", O_RDWR);
read(fd, buf, ...);      // 等按鈕中斷
write(fd, "5", 1);       // LED 顯示 5
```

## 建置步驟
在 HW3 的 PetaLinux 專案（`~/hw3_linux`）中：
```bash
source ~/petalinux/2018.3/settings.sh
cd ~/hw3_linux
petalinux-create -t modules --name btnled --enable
petalinux-create -t apps --template c --name btnapp --enable
cp driver/btnled.c            project-spec/meta-user/recipes-modules/btnled/files/
cp app/btnapp.c               project-spec/meta-user/recipes-apps/btnapp/files/
cp device-tree/system-user.dtsi project-spec/meta-user/recipes-bsp/device-tree/files/
petalinux-build
petalinux-package --boot --fsbl images/linux/zynq_fsbl.elf \
    --fpga images/linux/system.bit --u-boot --force
```
把新的 `BOOT.BIN`、`image.ub` 複製到 SD 卡。

### 編譯結果
```
NOTE: Tasks Summary: Attempted 3098 tasks of which 2997 didn't need to be rerun and all succeeded.
[INFO] successfully built project

$ tar tzf images/linux/rootfs.tar.gz | grep -E "btnled|btnapp"
./lib/modules/4.14.0-xilinx-v2018.3/extra/btnled.ko
./usr/bin/btnapp
```

## 測試方法（實機）

### 1. 準備 SD 卡
把 `~/hw3_linux/images/linux/` 的 `BOOT.BIN`、`image.ub` 複製到 SD 卡第一個分割區（FAT）：
```bash
sudo cp ~/hw3_linux/images/linux/{BOOT.BIN,image.ub} /media/sf_vmshare/   # 再從 Windows D:\vmshare 複製到 SD 卡
```
板子跳線設為 SD 開機（SW8：上上下下上上），PuTTY 選 COM6、115200，接著上電。

### 2. 開機進 Linux（目前需要在 U-Boot 手動開機）
U-Boot 印出 `No boot method defined!!!` 並停在 `Zynq>` 時，逐行輸入：
```
mmcinfo
fatload mmc 0 0x10000000 image.ub
bootm 0x10000000
```
正常情況：
- `fatload` 印出 `10002688 bytes read`
- `bootm` 之後開始出現 Linux 開機訊息
- 出現 `login:`，帳號、密碼都是 `root`

> `Zynq>` 是 U-Boot，不能下 Linux 指令；看到 `root@hw3_linux:~#` 才是 Linux。

### 3. 在 Linux 測試 driver
```sh
uname -a
dmesg | grep btnled               # btnled ready: /dev/btnled, base 0x43c00000, irq XX
ls -l /dev/btnled                 # crw-rw-rw- ... /dev/btnled
cat /proc/interrupts | grep btnled
btnapp 0xFF                       # write：LED 全亮
btnapp 0x00                       # write：LED 全暗
btnapp 0x0F -w                    # 先寫 LED = 0x0F，再等按鈕；每按一次 LED +1（0x10、0x11…）
btnapp                            # read：按按鈕 → Interrupt : N，LED 顯示 N；Ctrl+C 結束
cat /proc/interrupts | grep btnled   # 中斷次數應該增加
ifconfig -a                       # 確認 Ethernet（eth0）
```
沒有自動載入時先 `modprobe btnled`。

### 用 .ko 檔重新掛載 driver（rmmod → insmod）
`btnled.ko` 開機時會自動載入。示範手動掛載時，依序：查看 .ko 位置 → 卸載 → 用 .ko 檔掛載 → 確認。

**1. 查看 .ko 檔在哪裡**
```sh
ls -l /lib/modules/$(uname -r)/extra/
```
```
-rw-r--r--    1 root     root         10392 Dec  8 01:53 btnled.ko
```
路徑為 `/lib/modules/4.14.0-xilinx-v2018.3/extra/btnled.ko`：
- `/lib/modules/`：Linux 放 kernel 模組的固定位置
- `4.14.0-xilinx-v2018.3`：kernel 版本（`uname -r`）
- `extra/`：另外編譯、不屬於 kernel 本身的模組

**2. 卸載 driver**
```sh
rmmod btnled
lsmod | grep btnled        # 沒有輸出
ls -l /dev/btnled          # ls: /dev/btnled: No such file or directory
```

**3. 用 .ko 檔掛載 driver**
```sh
insmod /lib/modules/4.14.0-xilinx-v2018.3/extra/btnled.ko
```
（也可寫成 `insmod /lib/modules/$(uname -r)/extra/btnled.ko`）

**4. 確認**
```sh
lsmod | grep btnled
dmesg | tail -3
ls -l /dev/btnled
btnapp
```

實機結果：
```
root@hw3_linux:~# ls -l /dev/btnled
ls: /dev/btnled: No such file or directory
root@hw3_linux:~# insmod /lib/modules/4.14.0-xilinx-v2018.3/extra/btnled.ko
btnled 43c00000.btnled_ip: btnled ready: /dev/btnled, base 0x43c00000, irq 45
root@hw3_linux:~# lsmod | grep btnled
btnled 16384 0 - Live 0xbf018000 (O)
root@hw3_linux:~# dmesg | tail -3
btnled: Interrupt : 33 (btn=0x4)
btnled: Interrupt : 34 (btn=0x4)
btnled 43c00000.btnled_ip: btnled ready: /dev/btnled, base 0x43c00000, irq 45
root@hw3_linux:~# ls -l /dev/btnled
crw-rw-rw-    1 root     root       10,  58 Dec  8 04:15 /dev/btnled
root@hw3_linux:~# btnapp
Waiting for button... (Ctrl+C to quit)
```
- `insmod` 後立刻印出 `btnled ready`：probe 成功，取得位址 0x43c00000 與 irq 45（Linux 的 IRQ 編號，對應 GIC 61）。
- `dmesg` 裡的 `Interrupt : 33、34` 是卸載前的舊紀錄；重新掛載後 driver 的中斷次數從 1 重新開始（`/proc/interrupts` 的統計要重開機才會歸零）。
- `insmod` 要給 .ko 檔的完整路徑；`modprobe btnled` 只給模組名稱，會自己到 `/lib/modules` 找。
- `btnapp` 是使用者程式，不是模組，不能 `rmmod`。

### 卸載所有驅動模組再載回
`lsmod` 列出目前載入的模組（第一行 `Tainted: G` 是 kernel 狀態標記，不是模組）：
```
root@hw3_linux:~# lsmod
    Tainted: G
btnled 16384 0 - Live 0xbf020000 (O)
uio_pdrv_genirq 16384 0 - Live 0xbf000000
```
| 模組 | 說明 |
|---|---|
| `btnled` | 本作業的按鈕 / LED driver（`(O)` = out-of-tree，另外編譯的模組） |
| `uio_pdrv_genirq` | PetaLinux 預設載入的通用 UIO driver |

SD 卡、UART、Ethernet 等 driver 直接編在 kernel 內（built-in），不是 .ko 模組，不會出現在 `lsmod`，也不能卸載。

**卸載全部模組**（`btnapp` 若還在執行要先 Ctrl+C，否則 `rmmod btnled` 會顯示 in use）：
```sh
rmmod btnled
rmmod uio_pdrv_genirq
lsmod
ls -l /dev/btnled
```
實機結果：兩個模組都卸載，`lsmod` 只剩 `Tainted: G`，`/dev/btnled` 消失：
```
root@hw3_linux:~# rmmod btnled
root@hw3_linux:~# rmmod uio_pdrv_genirq
root@hw3_linux:~# lsmod
    Tainted: G
root@hw3_linux:~# ls -l /dev/btnled
ls: /dev/btnled: No such file or directory
```

**全部載回**（系統模組用 `modprobe` 給名稱；btnled 用 `insmod` 指定 .ko 檔）：
```sh
modprobe uio_pdrv_genirq
insmod /lib/modules/$(uname -r)/extra/btnled.ko
lsmod                      # 再次出現 btnled 與 uio_pdrv_genirq
dmesg | tail -2            # btnled ready: /dev/btnled, base 0x43c00000, irq 45
btnapp                     # 按按鈕 → Interrupt : 1 開始
```

| 卸載前 `lsmod` | 卸載全部模組後 |
|---|---|
| ![lsmod](docs/board_lsmod_all.png) | ![rmmod](docs/board_rmmod_all.png) |

> 註：U-Boot 不會自動開機（`No boot method defined!!!`），本作業採用上面第 2 步的手動開機，不影響 driver 測試結果。

### 測試結果：QEMU（已完成）
QEMU 只模擬 PS 端，沒有 PL 硬體，因此可驗證 driver 載入、device tree 對應、裝置檔與 open / write / read 流程；按鈕中斷與 LED 需實機驗證。完整紀錄見 [`docs/qemu_driver_test.txt`](docs/qemu_driver_test.txt)。

```
btnled 43c00000.btnled_ip: btnled ready: /dev/btnled, base 0x43c00000, irq 43
root@hw3_linux:~# ls -l /dev/btnled
crw-rw-rw-    1 root     root       10,  58 Jan  1  1970 /dev/btnled
root@hw3_linux:~# cat /proc/interrupts | grep btnled
 43:          0          0     GIC-0  61 Level     btnled
root@hw3_linux:~# btnapp 0xFF ; echo $?
0
root@hw3_linux:~# btnapp
Waiting for button... (Ctrl+C to quit)
```

| 項目 | 結果 | 說明 |
|---|---|---|
| app 格式 | `ELF 32-bit LSB executable, ARM` | 交叉編譯正確 |
| driver 載入 | 開機自動載入，`probe()` 成功 | udev 依 device tree `compatible` 與 `MODULE_DEVICE_TABLE` 自動 modprobe |
| 位址 | `base 0x43c00000` | 來自 device tree `reg` |
| 中斷 | `GIC-0 61 Level`（Linux virq 43） | 與 Vivado（IRQ_F2P[0]）及 bare-metal（61）一致，level 觸發 |
| 裝置檔 | `/dev/btnled`，char，major 10（misc），0666 | `misc_register` 自動建立，不需 `mknod` |
| write | `btnapp 0xFF` 回傳 0 | `open()` + `write()` 成功 |
| read | 停在 `Waiting for button...` | `read()` 正確阻塞等待中斷（QEMU 無按鈕） |

### 測試結果：實機
2026/12/10 用**自己 build 的 BOOT.BIN**（FSBL + bitstream + U-Boot）與 image.ub 從 SD 卡開機成功：

```
U-Boot 2018.01 (Dec 08 2026 - 02:15:50 +0000) Xilinx Zynq ZC702
DRAM:  ECC disabled 1 GiB
MMC:   mmc@e0100000: 0 (SD)
```

PS 設定正確（DDR 1 GiB、SD 0 可讀），FSBL 有載入 bitstream（`FPGA Done !`）。

按按鈕後的中斷計數（btnled 接在 IRQ_F2P[0] = GIC 61，level high）：
```
root@hw3_linux:~# cat /proc/interrupts | grep btnled
 45:         44          0     GIC-0  61 Level     btnled
```

Ethernet（PS Ethernet 0）也正常出現：
```
root@hw3_linux:~# ifconfig -a
eth0      Link encap:Ethernet  HWaddr 72:8E:CB:B9:A7:3E
          UP BROADCAST MULTICAST  MTU:1500  Metric:1
          Interrupt:26 Base address:0xb000
```

Driver 載入狀態：`btnled.ko` 位於 `/lib/modules/4.14.0-xilinx-v2018.3/extra/`，開機時自動載入（`lsmod`：`btnled 16384 0 - Live`），probe 成功並取得 `base 0x43c00000、irq 45`（Linux 的 IRQ 編號，對應 GIC 61）：
```
root@hw3_linux:~# lsmod | grep btnled
btnled 16384 0 - Live 0xbf008000 (O)
root@hw3_linux:~# dmesg | grep btnled
btnled: loading out-of-tree module taints kernel.
btnled 43c00000.btnled_ip: btnled ready: /dev/btnled, base 0x43c00000, irq 45
btnled: Interrupt : 1 (btn=0x4)
btnled: Interrupt : 2 (btn=0x4)
...
btnled: Interrupt : 9 (btn=0x2)
```
（`loading out-of-tree module taints kernel` 是因為模組不在 kernel 原始碼樹內編譯，屬正常訊息。板子的 BusyBox 沒有 `modinfo` 指令。）

| `.ko` 位置與 `lsmod` | `dmesg` 中斷紀錄 |
|---|---|
| ![ko](docs/board_ko_info.png) | ![dmesg](docs/board_dmesg.png) |

執行 `btnapp` 後按按鈕：kernel（`btnled: Interrupt : N (btn=...)`）和 app（`Interrupt : N (btn = ...)`）都收到中斷，次數持續增加，`btn` 值對應按下的按鈕：

![btnapp 實機輸出](docs/btnapp_board.png)

按按鈕時 LED 顯示中斷次數（完整影片：[`docs/demo.mp4`](docs/demo.mp4)）：

![實機展示](docs/demo.gif)

> 目前 U-Boot 停在 `No boot method defined!!!`，所以先在 `Zynq>` 手動開機：
> ```
> mmcinfo
> fatload mmc 0 0x10000000 image.ub
> bootm 0x10000000
> ```
> 推測原因：hw3_linux 專案是在 PS 還沒開 SD 0 時建立的，開機映像檔的儲存位置沒有自動改成 SD 卡（見問題表）。

## 遇到的問題與解決方法

| # | 問題 | 原因 | 解決方法 |
|---|---|---|---|
| 1 | bare-metal 程式不能直接放到 Linux 跑 | bare-metal 直接操作 GIC、暫存器；Linux 下這些歸 kernel 管 | 拆成 kernel driver（硬體存取、中斷）+ 使用者 app（open / read / write） |
| 2 | 第一版 driver 是照 AXI GPIO 寫的（0x11C、0x120 等暫存器，兩組 reg），換成自製 IP 後不能用 | 自製 IP 的暫存器、位址、中斷都不同 | 依 HW2 暫存器表重寫；device tree 從兩組 `reg` 變一組 |
| 3 | 參考 Xilinx Embedded Design Tutorial Example 12，版本是 2021.1 / Vitis / ZC702 | 與本環境 2018.3 / SDK 不同；範例沒有中斷 | 只沿用 `petalinux-create -t modules` 流程；改用 platform driver + device tree + misc device，並加上中斷 |
| 4 | 不確定 device tree 節點名稱與中斷號 | — | build 後查 `pl.dtsi`：`btnled_ip_0`、`<0 29 4>`、`0x43c00000`，與 Vivado / bare-metal 的 GIC 61 一致（61 − 32 = 29） |
| 5 | `/media/sf_vmshare` Permission denied | 使用者不在 `vboxsf` 群組 | 先用 `sudo cp`，再 `sudo chown -R tim:tim project-spec/`；長期解法 `sudo usermod -aG vboxsf tim` |
| 6 | 加入 driver 後能否用 QEMU 測？ | QEMU 沒有 PL 硬體 | 只能驗證載入、`/dev/btnled`、write；按鈕中斷與 LED 必須實機測 |
| 7 | 如何確認 driver 真的進了映像檔 | — | `tar tzf images/linux/rootfs.tar.gz \| grep btnled`；`dtc -I dtb -O dts images/linux/system.dtb \| grep -A3 btnled_ip@` |
| 8 | 自己的 BOOT.BIN 開機後停在 U-Boot：`No boot method defined!!!` | 推測：hw3_linux 專案建立時 PS 沒開 SD 0，PetaLinux 的開機映像儲存位置沒有設成 SD | 先在 U-Boot 手動 `fatload mmc 0 0x10000000 image.ub; bootm 0x10000000`；本作業採手動開機 |
| 9 | Block Design 加了 axi_timer / xlconcat | 中斷號碼可能改變 | device tree 不寫死 interrupts，改用 PetaLinux 自動產生的值（btnled 仍為 IRQ_F2P[0]） |

## 參考資料
- Xilinx Embedded Design Tutorials 2021.1, Zynq-7000 Example 12: Device Driver Development（架構參考）
- UG1144 PetaLinux Tools Reference Guide (v2018.3)
- Linux kernel Documentation: driver-model/platform.rst、misc devices
