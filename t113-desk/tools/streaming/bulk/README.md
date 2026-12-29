# DSC 开发板 · USB Bulk 视频通道

当前在 T113-S3、Tina 5.4、Windows 和已配对 DSC 上验证。板上须有新版 `side-screen`，电脑端须有包含 `sender.usb_bulk` 的新版串流组件。先按正常流程配对一次。开发板需要可用的 Linux 串口控制台和原 ADB 接口。请按目标板的实际序列号和串口改参数。

## 启动与恢复

在工作区根目录用 PowerShell 执行。先退出副屏回到卡片，保持上位机托盘运行。示例使用项目现有交叉编译环境及 Windows NDK，前两行只在构建时需要。

```powershell
$bulk = 't113-desk/tools/streaming/bulk'
python -B "$bulk/build.py" "$bulk/out"
& "$bulk/lab.ps1" -Serial $env:DSC_SERIAL -Port $env:DSC_UART -Action Start
```

1. 程序核对 ADB、串口的设备序列号和原始 USB 配置，在板上 `/tmp` 上传并校验文件。USB 会短暂重新枚举。等待 `Choose wired display` 提示后，在 40 秒内从已配对设备选择有线副屏。先切接口、后启动视频，避免发送器在 WinUSB 就绪前占用 ADB。
2. 看到 `configured`、`trial`、`confirmed` 才是完成。判断条件包括复合设备 ID、`bulk=1`、`connected=1`、`visible=1` 和连续递增的提交数。无损 v12 改查可见且有效的帧缓冲及递增的图像帧数，不要求视频解码提交。未通过时主机请求回退，板端另有 50 秒保护时间。
3. 已确认的会话持续到主动恢复、板子重启、端点进程停止或 USB 脱离配置约 12 秒。确认后切回卡片不会立即拆掉接口。如需限定时间的独立回放测试，启动时加 `-Duration 1200`（秒），此模式不等待桌面确认，到时自动恢复。

```powershell
& "$bulk/lab.ps1" -Serial $env:DSC_SERIAL -Port $env:DSC_UART -Action Status
& "$bulk/lab.ps1" -Serial $env:DSC_SERIAL -Port $env:DSC_UART -Action Restore
```

恢复时建议先返回卡片桌面。以串口的 `restored` 及原 `0xd002` 枚举为准。之后选择有线副屏会回到 ADB。若 USB 失联，仍可通过独立串口执行恢复；断电重启也回到原 USB 配置。`-Binary` 可指向已经构建的 `dsc-bulk`，`-Adb` 可指定现有 adb.exe。

## 实际数据路径

- Windows 端按已配对序列号、接口标识和两条高速 Bulk 管道选择 WinUSB，继续校验原 TLS 客户端证书、服务端证书和指纹。视频走双向 `DBV1` 分块，单块上限为 16 KiB。原设备缺少高速 Bulk 接口时，发送器会尝试 ADB 多路或单路。配对、诊断和控制仍可使用 ADB。
- 板端 `dsc-bulk` 持有 FunctionFS 端点，正常模式经抽象 Unix 套接字 `dsc.video.v1` 连接原接收器。解码当前帧时，接收线程预取下一帧，完整的纯 AVC 包可提前转换长度字段。复用已有的两段暂存区，没有增加整帧显示队列。不存在端到端零复制的假设。
- 这个 USB 配置只用于当前开发板临时测试。`0x4ee2` 是临时兼容性配置，正式产品应使用自己的 VID/PID 并验证新装 Windows 的驱动绑定。脚本不修改 Windows 驱动、配对证书和板子开机 USB 配置。

## 验收

正常副屏可通过 ADB 读取 `/opt/dsc/bin/side-screen ctl cadence` 和 `ctl status`。检查 `bulk=1`、`avc_ahead`、`commits`、`vwidth=2048`、`vheight=1536`、`verrors`、`fb_failures`。仅凭 USB 已配置、`fps10` 或 ADB 在线，无法判定实际视频路径或帧稳定性。

固定片测试需先释放桌面发送器，保留接收端在原画 60 模式、未连接。用 `receiver/tests/native_link.py` 指定 `clip`、`--adb`、`--serial`、`--config`、`--require-bulk`、`--loops 30` 和 `--output`。无线对照改用 `--wifi` 与 `--wifi-bps`，保留 ADB 读取计数。脚本分别报告帧间隔、解码表面末帧 CRC 与 `lcd_delta`。`passed` 只反映链路数据和提交节拍，不代表液晶面板无误码。

面板 60 Hz 是独立实验。仅针对本机 RGB565、四通道、204 MHz 像素时钟的面板，将行总长 2208 改为 2195，帧总行数保留 1549。工厂工具只在显式 `--panel60-lab --no-rgb565-dither` 且设置独立 `DSC_FACTORY_SUFFIX` 时接受实验时序。普通构建保持原时序。不能用单独的 Logo 引导文件代替固件或 OTA。
