# DSC 工厂镜像：T113-S3 / 128 与 256 MiB SPI NAND

此目录供私有开发工程使用。配套脚本位于 ../../deploy/factory；只适用于全新 factory-udisk-v1 布局。不要把这些脚本单独复制到旧双 UBI 设备，更不要在开发板原目录上执行 prepare.sh。新镜像的 /mnt/UDISK/side-screen 是可重建的运行目录，旧系统在该路径还存放启动镜像。

## 普通版与充电电池版 V2

普通板默认使用原来的文件名、分区和启动流程。V2 版本在根文件系统加入只读板型标记，启用 U73 充电状态与电压采集。**容量不决定板型**；只有装有 U73 且 PB4、PB5 专供充电控制的板子才选电池版。

| 参数 | 普通版 | 充电电池版 V2 |
| --- | --- | --- |
| `DSC_FACTORY_BATTERY_V2` | `0`（默认） | `1` |
| `DSC_FACTORY_NAND_MIB` | 未设置时为 128 | 未设置时为 256 |
| 文件名 | `DSC-T113S3-…-SPI-NAND-128MiB.img` | `DSC-T113S3-Battery-V2-…-SPI-NAND-256MiB.img` |

先在下面的构建命令前设置环境，所有步骤使用同一个窗口。用新的后缀，避免不同板型共用工厂目录。

~~~powershell
$env:DSC_FACTORY_SUFFIX='batt256a'
$env:DSC_FACTORY_BATTERY_V2='1'
$env:DSC_FACTORY_NAND_MIB='256'
~~~

本次更换后的 U4 是 `EF AA 21`（W25N01GV，128 MiB）。使用 `DSC_FACTORY_BATTERY_V2=1` 和 `DSC_FACTORY_NAND_MIB=128`，并另选后缀。确认电池版 PE8 接两路背光 EN、PE9 接屏电源，详见[开机验证](../../device/BATTERY.md)。

之前的 256 MiB U4 读回 ID 为 `C8 52`（GD5F2GQ5UE）。内核与启动程序必须识别 2,048 个块，每块 64 页，每页 2,048 字节主数据。256 MiB 构建会检查两份启动程序和 Linux 解压后的设备表。烧录包保留全志封装，不能按裸 NAND 数据从偏移 0 顺序写入。保留 UBI 分区顺序和既有根文件系统上限，最后的 UDISK 由板端按剩余可用容量分配，需在实际设备核对；不能用 IMG 文件大小推断 NAND 容量。

更换板型时用另一个后缀，并明确重设两个环境变量。普通版安装包不带电池标记，使用 256 MiB 容量也不例外。通用镜像禁止携带单机供电额度。完整说明见[电池与充电](../../device/BATTERY.md)。

## 在工作区根目录重建

工作区根目录指 `T113_SOR/`。可用 `DSC_TINA_BASE` 指向包含 `images/` 和 `logs/` 的基线目录，`DSC_DASH` 指向本机的 `dash.exe`。下文 `boot_supervisor.py` 的 `--shell` 也要传入对应的路径。

Windows 构建另外需要 `t113-desk/.build/receiver-sdk/` 内导出的 Cedar 头文件、共享库和 TLS 静态库。具体层级见 [接收端编译脚本](../streaming/receiver/build_windows.py)。`windows-cross-inputs` 需包含 `ready`、`include/`、`freetype2/`、`lib/`、`link-libs/`、`objects/libdesk_json.a`、`objects/libdesk_lua.a` 与 `libdesk_lvgl.a`。启动素材 `marks.bin` 是匹配版本的 `dsc-splash --frames` 输出，按原始二进制保存。上述本地输入均不进 Git。

本机输入：Python（含 pyelftools，开启 assert）、Android NDK 28.2.13676358 的 Windows LLVM、D:/msys2/usr/bin/dash.exe；t113-desk/.build/home-charcoal/windows-cross-inputs、.build/https-arm、vendor、output/dsc-board-20261204/lib；由 `DSC_TINA_BASE` 指定的已验证底包与日志（默认 `~/T113S3-build`）；tmp/dsc-boot-1214/marks.bin（U-Boot 启动画面）；tmp/dsc-image-1216 的 original.tar、bin 下的 squashfs 工具、openixcli.exe 及同目录的 libusb-1.0.dll；tmp/dsc-package-1216 的 base、bootmeta.json、base-sha256.json；output/dsc-firmware-20261216 下的 0.9.1-preview.3 全资源包及清单。此版固定依赖该基线，重建时替换运行程序、启动服务和系统配置。ARM 依赖和基础包未加入上位机开源目录。

默认输出 tmp/dsc-factory-build。建议在同一个 PowerShell 窗口先设置 $env:DSC_FACTORY_SUFFIX='r4'（用未占用的 1 至 24 位英数编号），所有镜像脚本都会改用 tmp/dsc-factory-build-r4。下方 boot_supervisor.py 的两个路径需手工带上相同后缀。请按顺序执行，不要并发构建：ARM 中间对象目录共用。

build.py 从 device/CMakeLists.txt 取 desk_core 全部源文件，重新编译、重建静态库并核对成员。修改设备结构体后不要混用旧的目标文件。完整构建还会编译副屏接收器，核验其摘要后将它放入只读分区的 `/opt/dsc/bin/side-screen`。接收器的字形构建需要 Pillow。该步骤也会重建 Linux 的 dsc-splash 和 device/boot/build.py 生成的 U-Boot 启动画面。任一步失败就停止。

~~~powershell
python -B t113-desk/tools/factory_image/build.py
python -B t113-desk/tools/factory_image/make_img.py
python -B t113-desk/tools/factory_image/firstboot.py
python -B t113-desk/device/tests/boot_supervisor.py --shell D:/msys2/usr/bin/dash.exe --archive tmp/dsc-factory-build/readback.tar --output tmp/dsc-factory-build/supervisor-result.json
~~~

make_img.py 生成 IMG、SHA-256 和清单，解包后核对分区、文件权限、设备节点和 ARM 动态库依赖。firstboot.py 使用镜像解包后的脚本和临时挂载目录，替换最后的 ARM 执行边界；boot_supervisor.py 使用临时子进程、缩短的超时和模拟重启。以上命令不访问实体板，不含烧录。输出 audit.json、firstboot-result.json、supervisor-result.json 只说明镜像检查和脚本测试结果，整机验收另计。


## 正式版加密升级

这是单设备应用核心升级。手机和电脑只下载、验证目录和传递密文。启动区、系统分区、验签助手和板上配置不在增量包内。启动时 Linux 仍执行解密后的程序，未做整盘加密或硬件安全启动。

### 首次出厂

在离线发布机保存 Ed25519 厂商密钥和每台设备的独立密钥。设备和厂商私钥都放在工作区外的专用加密存储，Windows 用访问控制限制到发布账户，Linux 目录 0700、文件 0600。正式厂商签名和更新目录签名必须是不同的密钥。向服务器只部署厂商公钥 vendor.pub.pem（SPKI PEM）。

以下命令在工作区根运行。$stamp 是本次构建的唯一英数字标识（不超过 24 字符），$version 是正式版本 x.y.z，$pub 是厂商公钥文件。开发构建使用独立终端，不设置 DSC_FACTORY_VERSION 和 DSC_RELEASE_PUBLIC_KEY_HEX。两个参数只设一项会拒绝构建。

~~~powershell
$tools = 't113-desk/tools/factory_image'
$env:DSC_FACTORY_SUFFIX = $stamp
$env:DSC_FACTORY_VERSION = $version
$env:DSC_RELEASE_PUBLIC_KEY_HEX = node "$tools/release.cjs" public-key $pub
if ($LASTEXITCODE) { throw 'Invalid vendor public key' }
$build = "tmp/dsc-factory-build-$stamp"
foreach ($step in 'build.py','make_img.py','firstboot.py') {
    python -B "$tools/$step"
    if ($LASTEXITCODE) { throw "Failed: $step" }
}
python -B t113-desk/device/tests/boot_supervisor.py --shell D:/msys2/usr/bin/dash.exe --archive "$build/readback.tar" --output "$build/supervisor-result.json"
~~~

检查 audit.json、firstboot-result.json 和 supervisor-result.json 后，在工厂按正常流程安装该基础镜像。它包含同一厂商公钥的核心与更新助手，不含任何设备密钥。仅为新设备生成一次密钥。$updateId 来自上位机「设备工具 → 固件管理 → 设备标识」的 32 位更新编号，$serial 是可信 USB 工位上的序列号，$vault 指向已备份的外部密钥库。不要将测试密钥用于正式产品。

~~~powershell
node "$tools/release.cjs" new-device $vault $updateId
python -B "$tools/enroll_device.py" $build $vault $updateId --serial $serial
# 上一步确认镜像、运行程序、更新编号相符后才执行写入：
python -B "$tools/enroll_device.py" $build $vault $updateId --serial $serial --install
~~~

工具使用本机默认 ADB 服务，检查出厂与运行中的两个二进制文件，再对照设备编号。通过 USB 二进制通道写入 /etc/dsc/core.key，文件 0600，不覆盖已有密钥。重连后核对 protectedCore、provisioned、persistent 均为 true。不得经聊天、日志、HTTP 设置接口传递密钥。更换基础镜像前先确认外部密钥库可恢复。

### 之后的版本

使用同一个厂商公钥，为新版选择新的 $stamp 和更高的 $version，完整运行上面的构建和验证。$baseVersion 为屏幕当前安装版本；$build 指向新版构建；$batch 是已经建好的空批次目录。无需再生成或写入设备密钥。

~~~powershell
node "$tools/release.cjs" pack $build $baseVersion $vault $updateId $vendorPrivatePem $batch
~~~

只把该编号子目录中的 core.tar.gz 和 core.manifest.json 交给固件服务（[共用校验代码](../../firmware-server/lib.cjs)）。封包前检查 core-build.json、助手和核心哈希、目标版本及签名私钥，封包后用服务端同一函数验签。单机密文采用 AES-256-GCM 和随机 96 位 nonce。Ed25519 绑定机型、固定目标路径、基础版本、目标版本及完整密文（含认证标签）。固件库中的 Monocypher 4.0.3 用于 Tina 缺失的 Ed25519 校验，原始校验和和许可见 vendor/monocypher。

同卷的 sealed-replace-v1 只接收一个密文文件，预留 1 MiB。助手先固定旧文件的硬链接和哈希，完成验签、认证解密、ARM 格式校验后释放密文占用，再写临时程序并回读核对。原子切换后复核进程、设备和运行版本，失败则恢复原文件；失败恢复无法确认时保留日志及恢复材料。中途断电走出厂恢复/重试流程，不保证现场断电等同于正常在线回滚。断电测试使用专用样机。
