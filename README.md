# DSC 桌面屏 · T113-S3 固件

DSC 实体屏的板端工程。当前设备版本为 `0.9.2-preview.1`，面板为 2048 × 1536，支持普通版（默认 128 MiB SPI NAND）与[充电电池版 V2](t113-desk/device/BATTERY.md)（默认 256 MiB SPI NAND）。桌面端和移动端应用独立维护。

板端验证见[验收与复测](t113-desk/docs/ACCEPTANCE.md)。手机系统投屏见[Miracast](t113-desk/docs/MIRACAST.md)；配套软件在 [DSC](https://github.com/guapi-exe/DSC)。本仓库的源文件与可直接烧录的工厂镜像分开管理。

## V2 硬件设计与查线

[接口与接线](.agents/skills/dsc-t113s3-hardware/references/wiring.md) · [直供 / 充电装配和测点](.agents/skills/dsc-t113s3-hardware/references/power.md) · [实机诊断](.agents/skills/dsc-t113s3-hardware/references/bringup.md) · [硬件设计 Skill](.agents/skills/dsc-t113s3-hardware/SKILL.md)

下载源码后用浏览器打开 [board.html](.agents/skills/dsc-t113s3-hardware/references/board.html)，保留旁边的 `v2.js`。选择电池版或直供版，输入 `FPC5`、`U2.39`、`PE8` 或网络名，点开同网器件即可继续查线。图上显示封装位置，焊接时按实物 1 脚标记对照。电池版也可装 128 MiB NAND，打包前先核对 U4 和分区。

在本仓库使用 Codex 时，可输入「使用 `$dsc-t113s3-hardware` 核对 GT928 接线和背光使能」。也可直接在仓库根目录运行：

```sh
python .agents/skills/dsc-t113s3-hardware/scripts/board.py --variant battery PE8 FPC5.3
```

## 源码入口

| 目录 | 内容 |
| --- | --- |
| [device](t113-desk/device/README.md) | 原生运行时、LVGL 渲染、G2D、GT928 触控、滚轮、IMU、网络、本地 API 及更新助手 |
| [cards](t113-desk/cards) | 13 张内置卡片：时钟、日历、天气、设备状态、电脑性能、便签、AI 用量、3D 打印机、音乐、GitHub、服务器、智能家居和动态卡片 |
| [streaming/receiver](t113-desk/tools/streaming/receiver) | USB / Wi-Fi 副屏接收、Cedar 视频解码、画面合成和输入回传 |
| [streaming/bulk](t113-desk/tools/streaming/bulk) | USB FunctionFS 与 Bulk 通道工具 |
| [device/boot](t113-desk/device/boot) · [bsp](bsp) | U-Boot 显示阶段、桥接芯片、板级配置、内核补丁和 TF 恢复代码 |
| [deploy/factory](t113-desk/deploy/factory) · [factory_image](t113-desk/tools/factory_image/README.md) | 启动服务、存储初始化、异常恢复、生成和校验工厂镜像、OTA 封包 |
| [protocol](t113-desk/protocol) · [vendor](t113-desk/vendor) | 通信结构、资源说明、第三方源码与补丁 |

## 在电脑上构建和测试

从仓库根目录执行。默认构建使用随库提供的 C 依赖，无需连接开发板、登录服务或提供密钥。

```powershell
cmake -S t113-desk/device -B .build/host -G "Visual Studio 17 2022" -A x64
cmake --build .build/host --config Release --parallel 6
ctest --test-dir .build/host -C Release --output-on-failure
```

Linux 可省略 `-G`、`-A`，使用本机 C 编译器。该构建用于调试业务逻辑和离屏渲染，不能烧录到设备。

## 构建板端版本

- 使用已有 Tina SDK 交叉编译：[工具链文件](t113-desk/device/cmake/tina-arm.cmake) 与 [ARM 编译说明](t113-desk/device/README.md#build)。
- 生成 SPI NAND 镜像：按[工厂构建说明](t113-desk/tools/factory_image/README.md)准备外部输入。从仓库根目录运行脚本，保留 `t113-desk/`、`tmp/` 和 `output/` 的相对位置。`tmp/` 和 `output/` 是本机输入与输出目录。
- `bsp/` 收录本板的适配代码及参考配置。它不包含完整 Tina Linux、U-Boot 和厂商 SDK。原厂底包、编译工具、私有库、设备数据、签名密钥和成品镜像均在仓库外管理。
- 内核显示缓存可用 `DSC_DISPLAY_CACHE` 指定（默认 `~/T113S3/build-cache/ipad4-display`）；底包输入基目录 `DSC_TINA_BASE` 默认为 `~/T113S3-build`。TF 入口 `bsp/boot/build_tf_boot.py` 另需 `DSC_ARM_GCC_ROOT`。板端 CMake 交叉编译前明确设置 `TINA_SDK`，常用路径 `~/T113S3/Tina-Linux`。
- 副屏接收器支持[完整构建和按工厂底包压缩](t113-desk/tools/streaming/receiver/README.md)。只读基线不明时使用完整版本。
- [第三方来源和许可](t113-desk/THIRD-PARTY-NOTICES.md)；各组件的原始许可证保留在对应目录。
