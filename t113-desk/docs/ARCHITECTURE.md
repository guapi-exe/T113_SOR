# 体系结构与数据边界

```mermaid
flowchart LR
  CC[CC Switch SQLite] -->|只读统计| Rust[Tauri 2 / Rust]
  React[React 管理界面] <-->|IPC| Rust
  Rust -->|卡包、设置、数据快照| API[T113 HTTP 管理接口]
  API --> Store[本地状态与缓存]
  Provider[设备行情源 / ALSA / 系统采样] --> Store
  Store --> Lua[受限 Lua 卡片]
  Lua --> Scene[场景节点]
  Scene --> LVGL[LVGL / FreeType]
  LVGL --> FB[Linux framebuffer]
  Encoder[实体滚轮] --> Lua
  Printer[局域网打印机] <-->|MQTT TLS / HTTP API| Rust
  Idle[设备闲置计时与低亮时钟] --> LVGL
  Logs[五种工具的本机会话记录] --> Native[有界增量解析与缓存]
  Native --> Query[按工具/供应方/模型/日期查询]
  Query --> Widgets[组件注册表与数据绑定]
  Layout[版本化看板 JSON] --> Widgets
  Widgets --> React
  Tray[系统托盘与原生调度] --> Rust
```

## Windows 上位机

Tauri 2 使用系统 WebView2，React/TypeScript/Vite 提供中文管理界面，Rust 处理 SQLite、文件、凭据、Lua 预览、导入导出及网络通信。管理状态保存在应用数据目录，使用临时文件和原子替换；配对令牌和行情密钥使用 Windows Credential Manager，不保存在前端 localStorage 或卡片源码中。

0.3 默认由原生托盘与调度器启动，主窗口按需创建。原生用量不依赖 CC Switch，旧数据库是单独的只读兼容入口；二者不相加。看板是上位机分析工作区，布局、数据查询和组件实现分层，接口及扩展规则见 `DASHBOARD-FRAMEWORK.md`。新麦克风配置 API 源码的交付与尚待完成的 ARM/实板验证见 `BOARD-AUDIO.md`。

0.2 的局域网打印机管理使用独立连接配置和状态存储，不把访问码放入卡片包。Moonraker/OctoPrint 使用公开 HTTP API；拓竹使用受用户所启用固件模式约束的 LAN MQTT。请求前验证目标地址、凭据与权限，命令发送和设备确认分别记录。打印机轮询不会阻止用户查看界面或编辑其他连接。

参考对象是 [CC Switch 官方项目](https://github.com/farion1231/cc-switch)。本项目读取其可用的统计表，不依赖其前端内部状态，不修改原数据库或供应商配置。不同版本先探测表和字段。input Token 语义、代理日志/会话导入去重、历史聚合都按实际可用字段处理。未知字段和未支持数据应产生提示并保留旧缓存。

本地 Token 统计、价格估算、供应商返回的已用额度、账户余额属于不同概念。当前版本集中实现 Token/请求/费用记录统计，不伪造剩余额度。对话页面默认展示元数据；CC Switch 统计库没有完整正文时不声称已同步聊天记录。

## 设备端

原生程序使用 C99、Lua 5.4、LVGL 8.1。Lua 每次调用创建受限 VM；卡片包、设置、运行状态和数据缓存持久化到设备可写目录。退出上位机不终止卡片时钟、滚轮、轮播、便签、音频或设备信息；在线数据仍取决于设备网络和已配置数据源。

屏保时钟是独立内置场景，即使普通时钟卡被停用也可运行。闲置计时使用单调时钟，显示时间使用系统时钟和配置时区；真实输入、程序轮播和后台刷新分别处理。低亮度与醒来亮度由同一背光控制器管理，仅有效值变化时更新 PWM。按用户选择，本版不引入光感或昼夜自动调光。

图形使用 RGB565 输出、64 行绘制条和有限字体缓存。2048×1536 单份 RGB565 像素缓冲约 6 MiB。这是缓冲大小计算，不代表整机实测峰值内存。电脑模拟器的性能也不能直接等同于 T113 实机帧率。

行情提供商当前为 Alpha Vantage，设备默认所有代码合计每小时至多请求一次，并持久保存下一次允许时间，重启不会清空等待时间。官方标准免费额度目前为每天 25 次；电脑上主动刷新及其他客户端也会消耗同一 key 的额度。API 权限、市场覆盖和延迟以提供商账户为准。[官方额度说明](https://www.alphavantage.co/support/)

接口没有返回历史数据时不会编造走势，设备仅累积实际取得的报价。音频卡使用本机 ALSA 的 RMS/峰值/频带；未编译 ALSA 或无可用输入时明确显示不可用。

## 显示模式与旧副屏

卡片模式和既有有线/无线副屏程序不能同时拥有 framebuffer。程序共享 `/tmp/lv-native-display.lock`，通过显式配置的 legacy helper 切换。没有安装适配器时模式切换返回不支持，不把状态伪装成成功。旧程序和原有启动配置保持独立，可在硬件恢复后集成验证。

启动器为新运行时设置自己的库路径，legacy helper 调用旧程序前恢复原来的库搜索路径，避免新 HTTPS 库意外影响已有视频程序。

## 管理接口

端口默认 17832，默认只绑定 127.0.0.1。开启局域网监听时显式使用 `--bind 0.0.0.0`。除非敏感的 health 以外，读写接口都使用 `Authorization: Bearer <配对令牌>`。具体路径和数据结构在 `protocol/types.ts`。

当前接口是 HTTP，适用于可信局域网或本机 ADB 端口转发；部署时不要直接暴露到公网。令牌授权不等于传输加密。卡片不接触令牌或 API 密钥。生产部署可在外层加 TLS 或专用加密传输。

## 资料

- [Tauri 2 官方架构](https://v2.tauri.app/start/)
- [CC Switch 用量统计说明](https://github.com/farion1231/cc-switch/blob/main/docs/user-manual/en/4-proxy/4.4-usage.md)
- [CC Switch 数据库结构](https://github.com/farion1231/cc-switch/blob/main/src-tauri/src/database/schema.rs)
- [CC Switch 统计口径辅助代码](https://github.com/farion1231/cc-switch/blob/main/src-tauri/src/services/sql_helpers.rs)
- [Lua 官方源码](https://www.lua.org/ftp/)
- [Noto CJK 字体及许可证](https://github.com/notofonts/noto-cjk/tree/main/Sans)

依赖来源和校验值另存于 `vendor/sources.json`、`assets/fonts/sources.json`。第三方授权文本随源码/发行包保存。
