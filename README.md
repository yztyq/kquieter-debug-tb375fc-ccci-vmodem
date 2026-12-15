# TB375FC CCCI / vmodem 内核构建仓

用来给联想小新 Pad TB375FC（MT6897，联想内核 6.1.183-aphelion）补上 **MTK CCCI（ECCCI）/ CCMNI** 这条链，目标是让内核产出 `/dev/ttyCMIPC0`，从而让 ColorOS 17 里的 `libmipc.so` / `subsys_daemon` 能接上「通信共享」的虚拟 modem。

## 为什么要这个仓

- `libmipc.so`（ColorOS 底包 `odm/lib64`）里硬编码打开 `/dev/ttyCMIPC0`（备选 `/dev/wwanD0MIPC2`），不是 `/dev/vmodem`；
- 本机 DTB 里 `mddriver` 节点**本来就存在**且是 vmodem 形态（`mediatek,mdhif-type=<0x06>`、`md-generation=<0x189b>`、`md-vmodem-supply`），`ccci_ccif` / `dpmaif` / `md-power-o1` 也都在；
- 但出厂 `vendor_dlkm` 里**一个 modem 相关 .ko 都没有**，所以这条链从来没被拉起过；
- 直接把模块 `insmod` 进运行中的系统会崩（`ccci_md_all` 一注册就去动 CCIF / 电源域），必须在**开机时由 `modprobe` 按依赖顺序加载**。

## 官方底包

本仓不存源码，CI 里现拉摩托罗拉官方内核包（含 MT6897 的 P98300DA2 设备树与 `kernel_device_modules-6.1` 里的 `ccci_util` / `eccci` / `ccmni` 源码）：

```
https://github.com/MotorolaMobilityLLC/MotoTablets/releases/tag/Kernel-6.1.78
```

官方 `mgk_64_k61_defconfig` 里已经有：

```
CONFIG_MTK_CCCI_DEVICES=y
CONFIG_MTK_ECCCI_DRIVER=m      # 会 select MTK_NET_CCMNI
CONFIG_MTK_ECCCI_C2K=y
CONFIG_MTK_ECCCI_C2K_USB=m
```

缺的是 `CONFIG_MTK_ECCCI_CCIF=m`（CI 里自动追加），以及 `CONFIG_MTK_ECCCI_DEBUG_LOG=y`（调试用）。

## 用法

Actions → `build-kernel-ccci` → Run workflow。产物在 artifact `kernel-6.1.78-ccci`：

- `Image` / `Image.lz4` / `vmlinux`
- `kernel_dist.tar.gz`（vendor 模块 + `modules.load*`，用来塞进 vendor_dlkm）
- `Build_log.txt`、`defconfig-used.txt`

## 注意

- 官方包是 6.1.78 基线，本机跑的是 `6.1.183-aphelion-v1.7.0+`，模块 vermagic 与 CRC 对不上时不能直接热装；要么刷同源 Image，要么只取模块并按需做 vermagic 处理。
- `md-vmodem` 依赖 `md-vmodem-supply` / `md-vsram` / `md-vdigrf` 三路 regulator，DT 里若缺 phandle，probe 会 defer。
- 一切改动都在 boot / vendor_dlkm，出错可用 v56 线刷包回滚。

## 2026-12-15 关键进展：真凶是 bootloader（LK）把节点关了

实机核对（v67/v68 系统，slot `_a`，`ro.boot.version=WiFi`、`ro.boot.boardid=P98300FA2`、`md_sec` 全零）：

| 来源 | mddriver 状态 | 说明 |
| --- | --- | --- |
| `vendor_boot_a` 内的 DTB（0x372e040，411836 字节） | `status = "okay"`、`mdhif-type=<6>`（vmodem） | 出厂 DT 本来就是 vmodem 形态 |
| `dtbo_a`（1 个 entry，191097 字节） | 只加了 `ref-args = "md_disable"` | 没有改 status |
| 运行时 `/sys/firmware/fdt`（613698 字节） | `status = <0x64697361 0x626c6564>`（"disabled" 的 cell 写法）+ `ref-args=md_disable` + `ccci,modem_info_v2` + `md1_ccb_*` | 多出来的属性 `lk_a.img` 里都有字符串，而 vendor_boot/dtbo 里没有 → **是 LK 在交给内核前补的** |

后果：`of_platform_populate()` 直接跳过该节点 → `/sys/bus/platform/devices/` 里没有 `mddriver` →
`ccci_md_all` 即使 insmod 成功也无设备可绑 → 永远没有 `/dev/ttyCMIPC0`（`lsmod` 里 8 个模块全在，`ci` 但无 tty）。

因此改 DTS / 重编 dtbo 都没用（LK 每次开机都会覆盖），正确做法是在内核侧把节点「救回来」：

```
md_force_probe.ko  ->  改写 /soc/mddriver/status 为 "okay"
                    ->  of_fwnode_handle(node) + platform_device_register_full(name="ccci_md_all")
                    ->  之后按顺序 insmod ccci_* 才会真正 probe
```

`md_force_probe/` 即该模块源码，CI workflow `build-md-force` 负责编译出 `.ko`。
