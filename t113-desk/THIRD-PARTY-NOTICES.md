# 第三方来源

本项目实现参考 CC Switch 的数据模型和管理方式；不包含用户数据库、供应商密钥或聊天历史。参考链接在 `docs/ARCHITECTURE.md`。本地代码与发行文件未发布到外部服务。

0.3 的原生用量解析器为独立实现，按各工具发布的记录结构核对语义，不在运行时启动或依赖 CC Switch。所检查的 CC Switch、Codex、Claude Code、Gemini CLI、OpenCode 与 Pi 来源、固定提交和具体字段说明见 `docs/NATIVE-USAGE.md`；没有复制这些项目的实现体。新增 Tauri autostart / single-instance 插件的精确版本和传递依赖由 Cargo.lock 记录。

0.3.1 的界面参考 CC Switch 官方发布截图及设置、用量组件的组织方式，具体链接和固定提交见 `docs/design/UI-0.3.1.md`。上游参考资料只用于设计核对；Windows 应用仍使用本项目的组件和 Lucide 图标，不打包 CC Switch 的截图、商标或用户数据。

| 组件 | 本项目使用方式 | 授权 / 来源 |
| --- | --- | --- |
| miniaudio 0.11.23 | 本机音乐的 MP3、FLAC、WAV 解码及重采样。 | MIT-0；`vendor/miniaudio/SOURCE.md`，授权原文见 `vendor/miniaudio/miniaudio.h` 文件末尾 |
| stb_image（Sean Barrett 等） | 游戏库本地 JPG / PNG 封面解码，只启用这两种格式。 | MIT；`licenses/stb-image.txt`、`vendor/stb/SOURCE.md` |
| binjgb（Ben Smith） | 掌机游戏的 GB / GBC 模拟核心（含本地修改）。内置游戏《星港》和《脉冲》为 DSC 原创。 | MIT；`vendor/binjgb/LICENSE`、`vendor/sources.json` |
| libxnes（Jianjun Jiang） | FC / NES 模拟核心，含移植、内存访问和卡带读取调整。《双轨》为 DSC 原创。 | MIT；`vendor/libxnes/LICENSE`、`vendor/sources.json` |
| SkyEmu（Skyler Saleh） | 仅集成 GBA 核心，载入、音频与存档由 DSC 管理。《跃迁》为 DSC 原创。 | MIT；`vendor/skyemu/LICENSE`、`vendor/sources.json` |
| Cult-of-GBA BIOS（DenSinH、fleroviux、Sky） | 使用 SkyEmu 附带的开源 GBA 替代 BIOS。 | MIT；`vendor/skyemu/BIOS-LICENSE`、`vendor/skyemu/src/gba_bios.h` |
| Lua 5.4.9 | 设备端源码；上位机 mlua 的 vendored Lua | MIT；`vendor/lua/doc/readme.html`、`vendor/sources.json` |
| LVGL 8.1.0 | 设备原生渲染 | MIT；`vendor/lvgl/LICENCE.txt` |
| cJSON 1.7.19 | 设备 JSON | MIT；`vendor/cjson/LICENSE` |
| Noto Sans CJK SC | 中文字体 | SIL OFL 1.1；`assets/fonts/OFL.txt` |
| Tauri 2 / React / Vite / Lucide | Windows 管理应用 | 各包许可证；具体版本由 `desktop/package-lock.json`、`desktop/src-tauri/Cargo.lock` 固定 |
| Lucide 0.468.0 | 实体屏标准图标；原始 SVG 与 64×64 抗锯齿透明蒙版 | ISC，含 Feather MIT 来源；完整声明和哈希见 `assets/icons/lucide/LICENSE.txt`、`assets/icons/lucide/provenance.json` |
| FreeType / ALSA | Tina SDK 提供的设备库 | 各自上游授权，按现有 SDK 构建；设备发行包保留 SDK 库授权说明 |
| libcurl / OpenSSL | 独立构建的 ARM HTTPS 依赖 | 上游许可证和固定版本来源随独立构建产物保存 |
| XZ Embedded | 小容量 Flash 部署的流式 XZ 解包 | 0BSD；`vendor/xz-embedded/COPYING`、`sources.json`，固定提交 `52f2742ffcc8e19ad8fed94c03b8b16337b28bd0` |
| Mozilla CA bundle | HTTPS 服务端证书验证 | 来源与校验值见 `assets/certs/` |
| T113 G2D / ION / display 适配 | 既有本项目设备程序的接口适配 | 来源与校验值见 `vendor/sources.json`；仅在相应 Tina 内核上启用 |
| whale-on-desk 像素鲸鱼 | 四个原始 GIF、设备嵌入字节数组及管理页预览 | MIT；`vendor/whale-on-desk/LICENSE`、`provenance.json` |

完整第三方授权文本随 vendored 源码和字体保存。SDK 库不包含系统 C 运行时替换件。Windows 安装包为本地开发构建，不附带外部厂商背书。

DSC 0.4 的 MCP 服务是按 MCP 2025-11-25 规范实现的受限 stdio 服务，未把官方 SDK 作为产品运行时依赖。独立互通验收使用 MIT 授权的 `@modelcontextprotocol/sdk` 1.32.2，安装在项目测试缓存中；测试脚本与版本记录随源码提供。新界面参考的官方来源及授权范围见 `docs/design/UI-NEXT-REFERENCES.md`，产品不打包这些项目的截图；用于识别工具的图标来源见下文。

DSC 0.5 的屏幕伙伴素材来自 [cookiesheep/whale-on-desk](https://github.com/cookiesheep/whale-on-desk)，固定提交 `d50a2e45eddcb6cd1483820f9c4c1e8991913581`，保留 `Copyright (c) 2026 whale-on-desk contributors` 及完整 MIT 许可。只选用独立授权的像素鲸鱼，未打包其他项目的女仆形象、Live2D 模型或 DSH/Electron 运行时。原始 GIF 不改内容；C 数组是字节封装，管理页静态预览取自相同资源。设备对话和显示适配由本项目实现，副屏发送组件由 DSC 随包提供，组成与许可证保存在 streaming/licenses；虚拟显示驱动单独处理。


## 工具品牌标识

实体屏打印完成提示采用 Kenney 的 Interface Sounds 中的 `confirmation_002`，按 CC0 1.0 发布。原文件来源见 `licenses/kenney-interface-sounds.txt`。[Kenney Interface Sounds](https://kenney.nl/assets/interface-sounds)

便签触摸键盘使用从 mozillazg 的 pinyin-data 0.16.1 生成的离线拼音字表，保留 MIT 许可及著作权声明，见 `licenses/pinyin-data.txt`。[pinyin-data](https://github.com/mozillazg/pinyin-data)

数据接入和账户额度列表使用静态 SVG，不从网络加载，也不引入完整图标运行时。
LobeHub Icons static-svg 1.107.0 的选用图标为 MIT，原始包及每个文件的来源和 SHA-256 见 `desktop/src/assets/brands/sources.json`。
Pi、Oh My Pi、Hermes Agent 的标识取自各自项目官方仓库（MIT）；Roo Code 标识来自官方项目（Apache-2.0）。完整许可在 `licenses/tool-icons/`。
这些标识只识别相应工具，项目商标及名称属于各自权利人。

## 时区和地名

[时区表](protocol/time-zones.json) 由 [生成脚本](tools/generate_time_zones.py) 从 IANA tzdb 2026f 提取。中文城市、地区名称和英文搜索词采用 Babel 2.19.0 提供的 Unicode CLDR 数据，见 [Unicode License v3](licenses/unicode-time-zones.txt)。
