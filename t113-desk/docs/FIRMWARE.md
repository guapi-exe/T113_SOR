# DSC 固件仓库与更新边界

本文描述桌面端 `desktop/src-tauri/src/firmware.rs` 与 `protocol/firmware.ts`。仓库支持本地检查、导入、版本清单、重新校验、导出，以及用户明确配置的签名云目录检查。这个模块不执行归档内脚本、不连接设备写入、不修改启动 Flash，也不声称已建成云更新服务。

## 首版更新对象与现有设备布局

`tools/make_device_release.py` 生成 `t113-desk-<version>-arm-tina.tar.gz` 与同名 `.manifest.json`。归档根目录为 `t113-desk/`，包含 ARM 应用、资源、卡片、部署脚本、文档与可选私有共享库。现有旧清单只有 `archiveSha256` 和逐文件 `path/bytes/sha256`，没有可验证的目标型号、格式版本或发布版本。文件名不作为型号或版本依据。因此旧包可以校验、入库、导出；其 `version`、`targetModel` 为 `null`，`payloadMode=legacy`，`installMode=export-only`。

`deploy/start-desk.sh` 从自身位置解析应用目录，默认把配对令牌及运行状态放在 `/mnt/UDISK/t113-desk-state`。应用更新必须保留该独立状态目录、配对信息和现有设备系统库。运行包不允许覆盖 `libc.*`、`ld-musl*` 或 `ld-linux*`。

现有材料没有证明设备具有安全的系统 A/B 分区、可靠 bootloader 回退、掉电恢复或系统镜像在线刷写协议。`.img` 只能验证清单、大小与摘要并导出；无论可用空间多少，系统镜像都保持 `export-only`。型号字段是发布包声明，SHA256 本身不能证明发布者身份或系统分区兼容性。

已知实板空间可能非常有限，完整包中的 CJK 字体不能假定可保存双副本。首版设备应用升级必须由更新传输层另外完成设备能力查询、版本匹配、实际卷空间检查、暂存、激活、健康检查和回退。仓库显示 `staged-runtime` 只代表包符合应用更新格式，不代表当前设备一定能安装。

## 新清单格式

新版应用包沿用 `.tar.gz` 与独立 `.manifest.json`。下列清单可表达完整应用包：

```json
{
  "schemaVersion": 1,
  "kind": "device-runtime",
  "targetModel": "t113-s3",
  "version": "0.7.0",
  "payloadMode": "full",
  "baseVersion": null,
  "archiveSha256": "<归档原始字节的64位小写SHA256>",
  "files": [
    {"path": "bin/t113-desk", "bytes": 123456, "sha256": "<文件字节的64位小写SHA256>"},
    {"path": "deploy/start-desk.sh", "bytes": 456, "sha256": "<文件字节的64位小写SHA256>"}
  ]
}
```

所有文件都必须列入清单；归档文件路径为 `t113-desk/` 加清单中的相对路径。上述摘要和大小是占位说明，不能直接作为可导入包。`schemaVersion` 只接受 `1`，目标型号只接受 `t113-s3`，版本为最多 48 个 ASCII 字母、数字、点、下划线、加号或连字符。

`payloadMode=delta` 表示**替换文件集合**，不是二进制补丁。必须声明 `baseVersion`（允许同版本重新部署），而且必须包含主程序 `bin/t113-desk`。设备当前版本必须精确等于基线；缺少当前版本也不允许安装。差量包没有删除操作。首次实现时，设备端应继续采用自身明确允许的文件集合，不能把包内所有脚本直接执行。

`payloadMode=full` 的应用包至少包含主程序和 `deploy/start-desk.sh`；它不保证已经包含设备所需的全部外部运行库或字体，设备更新端仍须检查运行前提。系统镜像清单使用 `kind=system-image`、`payloadMode=full`，`files` 必须恰好包含一个原始镜像文件，文件大小及摘要必须与归档本体相同。系统镜像必须以 `.img` 导入。

## 校验和仓库行为

- 应用压缩包最多 256 MiB，展开文件总量最多 512 MiB，每文件最多 128 MiB，最多 8192 个文件。原始系统镜像为 512 字节至 2 GiB。
- 清单最多 4 MiB。仓库最多保留 32 个版本、归档总量最多 4 GiB。
- 检查归档整体 SHA256、全部文件大小和 SHA256，检查 `bin/` 可执行文件为小端 ARM32 ELF；拒绝未声明文件、缺失文件、重复路径和大小写冲突。
- 路径不得绝对化、穿越父目录、含反斜线、控制字符、Windows ADS 或保留设备名，不允许文件同时成为另一文件的父目录。
- 支持有界 ustar/PAX regular-file 归档；拒绝软／硬链接、设备节点、FIFO、特殊权限、稀疏文件和改变大小或链接布局的 PAX 字段。长路径通过 PAX `path` 处理，仍接受相同边界检查。
- 不直接把归档展开到用户目录。校验流式读取，gzip 完整尾部也必须通过校验；tar 结束后只允许填充零，不允许隐藏第二个包。
- 本地包 `authenticity=unsigned-local`；摘要一致性不等于发布签名。界面必须展示该区别。

导入会先把源归档和原始清单复制到仓库临时目录，再校验已复制字节，最后同卷重命名提交。失败不会替换已导入版本。按归档 SHA256 去重。每个版本保存于：

```text
<app-data>/firmware/packages/<archive-sha256>/
  archive.bin
  manifest.json
  package.json
```

`package.json` 保存版本、型号、导入时间、能力和警告等索引信息。列表中的完整性状态表示导入时的检查结果；真正导出或提交更新传输前，必须调用 `verified_archive` 重新验证仓库中的归档及清单。导出保留原始清单，不覆盖已存在的文件。此模块不提供设备激活或 Flash 写入入口。

`evaluate_capacity` 接收**更新实际目标卷**的可用字节、需要保留的旧文件实际字节数及当前版本。所需空间为压缩归档 + 展开文件 + 回退副本 + 1 MiB 余量，激活前不假定旧槽可释放。该函数是保守的同卷估算；若压缩包暂存与目标槽位于不同卷，传输层必须分别检查每个卷，不能混用 `/tmp` 和 UDISK 的可用空间。还必须检查更新端自身协议大小限制。

## 云目录配置与真实签名协议

默认源配置是 `url=null`、`publicKeyHex=null`、`channel=stable`。不预置虚构服务器或信任公钥。用户必须同时提供 HTTPS URL 与 32 字节 Ed25519 公钥（64 个十六进制字符）；不接受 URL 用户名、密码或片段。检查禁止 HTTP 重定向，限制 15 秒及最多 1 MiB 响应，不接受非成功状态。

云端文件是如下 envelope：

```json
{
  "algorithm": "ed25519",
  "payload": "<UTF-8 JSON目录原文，作为JSON字符串保存>",
  "signatureHex": "<64字节Ed25519签名，128个十六进制字符>"
}
```

签名消息严格定义为下列字节串，不重排或重新序列化 payload：

```text
UTF8("dsc-firmware-catalog-v1\n") || UTF8(payload)
```

其中 `\n` 表示一个真实 LF 字节 `0x0a`。这是普通 Ed25519 签名，不是 Ed25519ph。验证使用已有 `ring` 的 `signature::ED25519`，公钥只来自用户保存的云源配置。目录不能自行声明一个新公钥替换信任根。源码离线测试使用确定性测试私钥生成真实 Ed25519 签名并验证篡改会失败；测试密钥只用于 fixture，不能用作发布密钥。

payload 格式：

```json
{
  "schemaVersion": 1,
  "targetModel": "t113-s3",
  "channel": "stable",
  "issuedAt": "2026-12-06T00:00:00Z",
  "expiresAt": "2026-12-07T00:00:00Z",
  "releases": [{
    "id": "runtime-0.7.0",
    "version": "0.7.0",
    "targetModel": "t113-s3",
    "kind": "device-runtime",
    "payloadMode": "delta",
    "baseVersion": "0.6.0-preview.1",
    "archiveUrl": "https://example.invalid/runtime.tar.gz",
    "manifestUrl": "https://example.invalid/runtime.manifest.json",
    "archiveSha256": "<64位小写SHA256>",
    "manifestSha256": "<原始manifest文件字节的64位小写SHA256>",
    "archiveBytes": 123456
  }]
}
```

示例域名不会提供真实服务。签名目录最多 64 个版本；型号、通道必须匹配。签发时间不能超过本机时间五分钟，有效期不得超过 31 天，过期目录拒绝。记录上次签发时间和 payload SHA256，拒绝更旧时间，拒绝相同签发时间的不同内容；重复检查相同有效目录是允许的。目录过期后，工作区读取返回 `stale` 并隐藏过期候选项。配置云源、通道或公钥改变会重置该源的本地检查点，因此这些变更应由用户明确操作。

当前 `check_firmware_cloud` **仅检查目录**，没有自动下载、后台检查、自动安装或已部署云服务。后续下载实现须使用已签名条目固定的 HTTPS 地址、长度和摘要，先验证 `manifestSha256` 与 `archiveSha256`，再做同样的逐文件验证，并重新执行设备空间、基线与回退检查。不得把手工导入的相同文件名当作已通过发布签名的包。签名私钥不得随源码、桌面程序或设备发布。

## 设备更新层接入约定

1. UI 选择仓库中明确型号和版本的 `staged-runtime` 包。
2. 重新调用 `verified_archive` 获取已验证归档、清单和元数据。
3. 查询设备更新能力、当前应用版本、实际空闲空间和需要保留的旧文件大小。对差量包校验基线；空间不足时停止并说明原因。
4. 设备端把文件写入独立暂存槽，再次检查传输后的摘要和允许的替换路径。保存状态与配对信息；不执行归档附带的通用安装脚本。
5. 切换前保存回退点。激活后用设备版本响应及健康检查确认新应用；失败回退。只有健康确认成功后才考虑清理旧槽。
6. 整系统镜像、legacy 包、未知能力和无法保存回退副本的设备均不得绕过限制。

本模块的测试只使用本地临时 fixture，不触碰真实设备、不下载固件、不测试或宣称验证真实系统刷写。


## 首版桌面传输命令

`firmware_commands.rs` 暴露本地仓库命令及设备命令，`firmware_transfer.rs` 实现有界传输和持久任务状态。`stage_device_firmware({packageId})` 立即返回包含 `jobId` 的任务；后台重新校验仓库和允许的文件集合，查询设备能力，匹配型号和差量基线，检查实际空间，然后建立暂存任务。

首版仅传输最多 8 MiB / 64 个非空文件的差量应用包。空卡片源码或清单会在暂存前拒绝。路径白名单为 `bin/t113-desk` 与 `cards/<合法卡片ID>/card.lua`、`cards/<合法卡片ID>/manifest.json`。卡片 ID 为 2–48 个小写 ASCII 字母、数字、连字符，且以字母开头。归档中存在其他路径时整个传输拒绝，不静默过滤。文件内容经同一受限 tar 解析器重新逐个校验后读入有界缓冲区，没有一般文件系统解压接口。

每块最多 8192 字节，编码为十六进制 JSON。设备必须返回匹配的 `jobId`、`path` 和 `nextOffset`；任何错序或错误确认会停止传输。仅分块请求的连接失败或响应中断会以 150 ms、300 ms 短退避最多重试两次（含首次最多三次），每次复用完全相同的任务、路径、偏移和字节。设备分块接口必须幂等；只有收到正确 ACK 后才增加已传字节与进度。HTTP 错误、无效 JSON 和错误 ACK 不重试；stage、finish 与 activate 不使用此重试逻辑。`finish` 只有在设备返回 `ready` 时才算暂存完成。**ready 的 100% 表示暂存校验完成，不表示安装或重启成功。**

用户显式调用 `activate_device_firmware({jobId})` 才会触发一次激活 POST。发送前重新确认任务属于当前配对设备并且设备状态为 ready。持久化的 `activationRequested` 防止同一任务重发；请求连接中断时不能据此判断成功或失败，只查询设备任务。后台最多等待约 90 秒，仍无设备终态时保留 unknown，不把失联当作成功。设备明确返回 complete、rolled-back 或 failed 才作为终态。进程在上传期间退出后，任务恢复为 interrupted，不自动续传或自动激活。

任务元数据保存在 `<app-data>/firmware/jobs/<32hex-jobId>.json`，不保存配对令牌或归档内容。设备 HTTP 操作与其他控制共享 `Backend::device_gate`，正在上传时 UI 查询本机任务进度。新显式暂存请求可替换尚未激活的 ready 包；设备端也必须拒绝覆盖激活中的任务。

能力字段 `rollbackSupported` 表示受控应用 helper 回退能力。首版 `slotsSupported=false`，不宣称存在启动 Flash A/B 槽。若应用目录在 tmpfs/ramfs，设备返回 `persistent=false`、`storageKind=volatile`；界面应说明这是临时运行目录更新，系统重启后可能消失。设备能力和剩余空间不满足时，桌面不会开始上传。


## 打包已经构建的程序

以下脚本只打包已有文件，不调用编译器、不连接设备，也不执行更新 helper：

```text
python tools/make_dsc_preview_release.py --binary <已构建的dsc.exe> --output <干净输出目录>
python tools/make_device_release.py --binary <已构建的ARM主程序> --update-helper <匹配的ARM-dsc-update-helper> --output <应用包.tar.gz>
python tools/make_runtime_delta.py --binary <已构建的ARM主程序> --base-version <设备当前运行时版本> --version <新运行时版本> --output <增量包.tar.gz>
```

设备脚本原有 `--receiver <ARM副屏接收端>`、`--libs <已收集共享库目录>`、可选 `--output` 保持兼容。新增 `--update-helper` 只把通过 ARM32 ELF 头检查的既有 helper 放入 `bin/dsc-update-helper`，权限为 0755；不传该参数也可打包，但不能据此宣称包具有可用的更新回退能力。helper 的存在只是必要条件，运行时仍需检查目录权限、空间和实际设备能力。

设备完整包使用 tar.gz + 逐文件 SHA256 sidecar，并声明 schemaVersion=1、设备型号、版本及 payloadMode=full。包含 helper 不会把完整包变成在线 delta 包；首版传输白名单不允许更新 helper 自身。私有 tmux 的 launcher 与二进制同样使用 0755；所有被打包文件以已读取、已计算摘要的普通文件字节保存，不把构建目录中的库软链接直接写进归档。

`make_runtime_delta.py` 只打包单个已构建的 ARM 主程序，要求明确的基础版本与目标版本，检查目标版本字符串确实存在于二进制；输出 `.tar.gz` 及同名 `.manifest.json`。此检查不是运行证明，仍需暂存校验、设备启动健康检查和回退验证。脚本拒绝覆盖已有归档或清单；不会替用户选择基础版本，也不会写设备。

桌面便携包额外携带 `AI-INTEGRATION.md`、`FIRMWARE.md`、`CONNECTION-CONSOLE.md` 和对应类型协议；仍不包含用户配置、系统凭据、配对令牌、日志、固件仓库或终端会话数据。桌面程序及设备完整包的生产构建、真实设备暂存和显式激活属于独立步骤，打包成功不表示已验证实际硬件更新。


固件检查界面展示实际计算的完整 SHA-256。归档与清单不一致时，错误同时列出实测值和清单值，保留原文件并禁止后续传输。界面未收到字节进度时只显示检查阶段，不使用模拟百分比。
