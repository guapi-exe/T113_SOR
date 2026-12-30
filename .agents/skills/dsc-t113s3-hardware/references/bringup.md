# V2 实机核对与改板

[接线](wiring.md) · [供电](power.md) · [离线查线图](board.html)

## 先取证，再动板

记录 PCB 板次、U2 和 U4 丝印、实际装配、POWER / DATA / 电池 / TF 接入状态、启动方式与症状。只在已获授权的目标机读取，避免同时操作其他设备。以下命令在板端 shell 执行；节点不存在就注明，不自行申请 GPIO 或重启服务。

```sh
cat /proc/uptime
cat /proc/mtd
dmesg | grep -Ei 'spi.*nand|winbond|gigadevice'
cat /sys/class/graphics/fb0/virtual_size
cat /sys/class/disp/disp/attr/sys
grep -E 'LINK_VERIFIED|MIPI |BL_EN|panel-' /tmp/t113-boot.log /tmp/t113-side-link.log
cat /sys/class/gpio/gpio136/value
cat /sys/class/pwm/pwmchip0/period
cat /sys/class/pwm/pwmchip0/duty_cycle
```

| 现象 | 先查 | 如何缩小范围 |
| --- | --- | --- |
| 无启动记录 | 供电组合、SW1、TP7 串口、U4 与 TF | 只有串口芯片枚举不代表 Linux 已启动。可执行片内代码也不能证明 DDR 或 NAND 正常 |
| 有桌面进程但全黑 | PE9、C103.2、R42.2、R6.1、X3、U24 供电和 HPD | 链路检查找 `LINK_VERIFIED=1 RBR=06 lanes=4`。RGB565 的 `word_bytes=4096` 对应 2048 像素，`active_lines=1536`，同时检查 PCR 和启动脚本的完整判断 |
| 有图但背光不亮 | U64/U65 共用的 PE8，PD22/PWM7 与供电限亮 | `V2 BL_EN PE8=1` 只是启动动作，结合电压和占空比判断。显示引擎的 `backlight(0)` 不能代表外部背光关闭 |
| 触摸或重力不工作 | PE12/PE13、PB2/PB3，GT928 ID、触点数、IMU 重力向量 | 已有服务持有总线时看服务状态。对照静止和移动、正横屏和反横屏，分开验证方向与触点映射 |
| 充不进电或拔线后电量异常 | 已配对连接读取 `GET /v1/battery`，检查采样、供电、故障、温感、输入限流与实际电流 | U73 有端压不等于装了电池，PD13 不能直接作在位检测。不要根据 SOC 或配置电流反推实测功率 |
| 有声但弱或失真 | 分声道测 DAC、U18 输入、Q1 和 U18 供电 | 分清是否静音、削顶、供电跌落或负载异常；两端差分测量 |

## 手机投屏：先确认哪一路正在显示

用已有配对权限只读获取状态，不能切换模式来猜原来的分辨率。系统镜像读 `GET /v1/tv`，DSC 安卓客户端读 `GET /v1/cast`；两者与电脑扩展桌面是不同链路。优先让配对客户端把响应直接送到脚本的标准输入。不向仓库提交原始响应、令牌、屏幕名称、手机标识或地址。

```sh
python scripts/cast_report.py tv.json
python scripts/cast_report.py after.json --previous before.json --seconds 15 --plane display.txt
```

第二例只适用于未断开、未换档的同一次播放。`--seconds` 填两次采样的实际间隔。`display.txt` 是与后一次采样同时读取的 `/sys/class/disp/disp/attr/sys`。脚本不连接设备，也不留存输入。如果状态缺失、处于授权页或首帧尚不可见，先说清楚未确认的部分。

| 层次 | 证据 | 判读 |
| --- | --- | --- |
| 连接 | `miracastState=stream` 且 `playing` 和 `visible` 为真，或客户端 `active=true` | 只用活跃路径；系统镜像是 H.264，客户端按实际 `codec` |
| 协商 | `miracastMaxHeight`、`miracastSelectedHeight/Fps` | 依次为接收上限、手机所选行数和帧率；未提供宽度时不猜宽度 |
| 编码 | `videoWidth × videoHeight` | 以视频帧为准，不用解码缓冲区填充尺寸 |
| 内容 | `miracastActiveWidth × miracastActiveHeight` | 稳定画面连续采样，暗场、字幕和转屏可能影响检测 |
| 输出 | 显示图层 `crop` 和 `frame`，`displayDegrees`，`lcd output` | 以裁切尺寸匹配图层，考虑旋转；面板扫描率不是视频帧率 |
| 流畅度 | `miracastDisplayFps`，同会话 `decodedFrames`、`miracastPackets`、`miracastLost`、`miracastRepairs` 差值 | 分开报告接收、解码和显示。累计丢包不能单独说明当前故障；计数回退或重连时重新采样 |

例：1920 × 1080 的横向视频帧内，手机竖屏画幅可能只有 508 × 1080。裁切后显示为 722 × 1536，横纵均放大约 1.42 倍。去黑边可扩大画面，但不会增加输入细节。看宽视频可让手机横屏再投；看竖屏小字可用支持自适应的 DSC 安卓端，选「手机投屏 → 画质偏好 → 清晰」，再核对客户端实际编码尺寸。原生镜像的档位由手机选择；提高电脑副屏码率不会改变它。

## 改板时同步核对的文件

下列路径相对于固件仓库根目录。独立安装 Skill 后，在对应固件版本检索；不要直接套用历史开发板的 DTS。

| 功能 | 源码入口 |
| --- | --- |
| 启动、桥接、背光 | `t113-desk/device/boot/{display.c,bridge.h}`、`t113-desk/deploy/factory/{start-panel.sh,start.sh}`。`bsp/board/verified-kit/src/panel-gpio.c` 仍有旧 PD19 命名，V2 以 PE9 网表和实装为准 |
| 共用总线、触控、重力 | `t113-desk/device/include/panel_bus.h`、`t113-desk/device/src/{touch_goodix.c,orientation.c}` |
| 供电、音频 | `t113-desk/device/src/{battery.c,battery_control.c,battery_guard.c,audio.c}`、`t113-desk/device/BATTERY.md`、`bsp/board/init-t113-audio` |
| NAND 与出厂配置 | `t113-desk/tools/factory_image/{assembly.py,README.md}`、`/etc/dsc-storage/battery-v2`（板端装配标记） |
| 手机投屏 | `t113-desk/docs/MIRACAST.md`、`t113-desk/device/src/{tv_cast.c,tv_wfd.inc,wfd_link.inc,mobile_cast.inc}`、`wfd_media*` |

## 给 V2 增加器件

1. **找可用管脚。** 例如 PE0、PE1、PE3–PE7、PD15、PD16、PD19 在这份网表上只有 U2 自己，PD17、PD18 则没有网名。两种情况都不代表实板有可焊的引出点。查 PCB 铜层、芯片复用表、引脚电源域、启动程序及运行时占用。PD19 就是旧代码仍提到的反例。
2. **决定接法。** 增加 I²C 传感器时，先列总线电平、现有地址、外接模块上拉、总线电容、上电和休眠顺序。PE12/PE13 已由屏桥、触摸和 IMU 共用；需要共用时接入同一套总线仲裁。不要拿 PD20/PD21 当作普通 3.3 V 推挽输出。
3. **复核布线。** 对照连接器接触面、排线正反面和第 1 脚确认端序；MIPI、eDP、USB 的阻抗按目标 PCB 叠层计算，检查 P/N、通道顺序、参考地连续性和回流路径。网名和坐标不能替代走线检查。
4. **交付改板清单。** 每条改线写明原端点、新端点、电压域、上拉/下拉、复位默认态、涉及的软件和验证方法。分别核对直供和电池装配，按断电通断、限流上电、冷启、休眠唤醒、拔插电源的顺序记录结果。

## 图纸与装配复核

索引来源为 `T113S3_版本2` 的 S3 原理图、对应 PCB 顶层封装原点和直供/电池两套装配表。保留匿名网络原名，空字符串表示未接。顶视坐标由 EDA 的 mil 坐标换算为 mm：X 乘 0.0254，Y 乘 −0.0254，取两位小数。位置只用于找件，未导出铜层和制造数据。

1. 将立创 EDA 专业版导出的含 `components` 的网表对象或多设计 JSON 数组、按行记录的 `.epcb` 放在本地。在 Skill 根目录执行 `python scripts/board.py --netlist nets.json --pcb board.epcb`。可只提供其中一份。多设计时仅接受唯一 U2 料号为 T113-S3 的原理图。匿名网络如因重导出被重命名，需要人工复查端点。
2. 一一核对 262 个位号、1,020 个逻辑引脚（含 73 个未连接脚）、211 条非空网络。PCB 同号焊盘同网时合并，冲突时报错；U4 额外的 e29…e37 九个焊盘均须为 GND。退出码 0 表示指定检查通过，1 表示有差异或查询未命中，2 表示输入有误。
3. 对比脚本只比较端点及网络名。另行检查封装方向、型号、位置、装配值和不装清单；同时核对未上电时的默认拉阻、复用、时钟、供电与信号电平。不能用过版的索引覆盖新板。新板次单独保留索引和验证数据，提交前重新跑两种装配检查。
4. 对受影响的通路做冷启动、软重启、休眠唤醒及插拔测试，分别记录实测和待测。无法接触设备时明确只做了静态核对。

器件参考：[全志 T113-S3 数据手册，表 4-2 与封装图](https://linux-sunxi.org/images/7/73/T113-s3_datasheet_v1.6.pdf) · [ST LSM6DSM](https://www.st.com/resource/en/datasheet/lsm6dsm.pdf) · [TI TPS2116](https://www.ti.com/lit/ds/symlink/tps2116.pdf)。器件资料用于查管脚功能和限制，本板的具体连线以 V2 网表为准。
