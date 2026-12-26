# 板级代码

量产布局和当前启动显示的入口分别是 [factory_image](../t113-desk/tools/factory_image/README.md) 和 [device/boot](../t113-desk/device/boot)。本目录保留板级适配来源，单独构建应用不依赖这里的历史脚本。

- `board/`：LT8911EXB 的 GPIO、I²C、AUX 和链路初始化代码；含音频与性能启动脚本。`S98side-screen` 对应板上的 `/etc/init.d/t113-side-screen`。正式镜像的服务入口和面板启动策略以 [deploy/factory](../t113-desk/deploy/factory) 为准。
- `boot/`：Tina 5.4 内核适配、可选 Type-C 补丁、1008 MHz 设备树配置以及历史 TF 恢复代码。旧 TF 流程依赖另外准备的 awboot、内核目录、测试底包和独立的配网材料，不用于生成当前 SPI NAND 镜像。`recovery_extents.h` 仅对应当时的恢复文件，介质或镜像变化后需重新计算。
- `audio/`：音频设备树调整、对比及封装工具，工作数据位于仓库外部输入目录 `output/t113-audio-20261204/`。
- `reference-100ask-a4ec2a23/`：100ASK 原始板级参考 DTS、FEX 和环境配置，用于对照。实际显示时序和系统布局由当前构建脚本决定，不能将参考文件直接覆盖到目标板。

历史构建脚本保留原 SDK、工具链及中间目录的约定。迁移构建环境时，先确认路径和基线文件摘要。不要将本机 `.private`、原始镜像、已配对设备的数据或密钥加入 Git。
