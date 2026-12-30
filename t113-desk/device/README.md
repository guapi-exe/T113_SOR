# T113 Desk native runtime

## 无线投屏

在实体屏底栏选择「模式 → 无线投屏」。手机和屏幕连到同一局域网，或加入屏幕已开启的 DIRECT 网络。投屏时不用开电脑。

- **播放器投屏**：在支持 DLNA 的播放器里点「投屏」或 TV 图标，选择屏幕上显示的 DSC 设备名。搜不到设备时，检查两台设备是否在同一网段、路由器是否隔离访客、播放器是否允许访问本地网络。
- **扫码投屏**：用手机相机扫等待页的二维码，在浏览器里选照片、本机视频（MP4、M4V）或音乐（M4A、MP3、WAV），也可粘贴媒体文件直链。照片在手机端缩放；本机音视频最大 16 GiB，按需传输，每段最多 96 KiB，不写入屏幕闪存，播放期间请保持网页在前台。文件仍需使用设备能解码的编码，建议 H.264 MP4。普通分享页、直播列表和受保护的播放页不能直接用。
- **整屏镜像**：已配对的 Android 或 iPhone 可从 DSC 手机端发起系统录屏授权。等待页空闲时可直接开始，已播放的媒体需先停止。进入镜像会结束媒体接收服务，原扫码页失效。此入口由 DSC 手机端发送。支持 Miracast 的手机也可直接在系统「无线投屏」里选择 DSC，在实体屏点「允许」。系统投屏与手机端的分辨率、编码、反控支持不同，详见[手机系统无线投屏](../docs/MIRACAST.md)。目前没有原生 AirPlay 或 Google Cast 接收器。
- **方向**：跟随屏幕已有的旋转设置。「仅上下翻转」在 0° 和 180° 间切换，侧放保持上一次横屏方向。视频播放中、暂停时和照片都能转向。手机镜像静止时也会重新显示上一帧。四向自动模式下，部分横竖切换需要重新打开片源；只提供一次下载的片源建议使用「仅上下翻转」。
- **清晰度**：优先原尺寸播放。屏幕会先按 H.264 片源的分辨率、参考帧和剩余内存估算能否原画解码。内存不足或画面停止更新时，最多降低一次分辨率。支持跳转的视频会从上次进度附近续播。
- **声音**：屏幕的播放音量和手机或滚轮设置的投屏音量共同决定响度。两边都设为 50% 时，音频电平约为最大值的一半。低于 30% 可以细调小音量。静音或调到 0 时关闭外部功放，画面继续播放。暂停时也关闭功放。停止或播放结束后恢复原来的系统音量。
- **后台任务**：进入投屏后暂停桌面采集。播放视频时释放桌面画布、字体和动画缓存，暂停打印机自动轮询和取图，回到等待页后恢复打印机刷新。投屏期间仍可用触摸和滚轮停止播放。
- **控制**：按一下滚轮打开选项，默认选中「返回画面」。转到「退出投屏」再按一下返回桌面；媒体播放时可选择「停止播放」回到等待页，音视频还支持暂停或继续。长按滚轮可收起已打开的选项，空闲 12 秒也会自动收起。等待页和音频页可以点「选项」，画面上的普通轻触不会退出。开启 Android 触控回传时，菜单打开会先取消手机手势，菜单操作仅在本屏生效。菜单关闭时转动滚轮可调媒体投屏音量。

二维码用于打开带本次凭证的手机遥控页。退出接收服务或更换网络地址后需重新扫码；同一局域网中的 DLNA 播放器可以直接发现接收器。

实板协议检查：在设备等待投屏时运行 `python -B device/tests/tv_cast.py 屏幕IP sample.mp4`，样片用十秒以上的 H.264 MP4。加上 `--stall` 可先模拟片源无响应，验证超时后在同一页面重新投放。加上 `--finish` 可让 10～180 秒的样片在跳转后自然播完，确认退出视频图层后设备仍能应答。使用 20 秒以上、带音轨的 MP4 加上 `--audio-clock`，可检查静音、音量归零和恢复时进度是否倒退。省略文件可仅测试发现、服务描述和地址过滤。

The C process owns the card lifecycle, local clock, explicit JSON state, LVGL scene renderer, hardware input and device API. A computer is only needed to configure, install packages and synchronize computer-owned data. Installed cards continue to render and accept input without the desktop app.

## GT928 多点触控

在「硬件自检 → 多点触控」同时按下、交叉移动并逐个抬起触点。通过已配对连接检查 `/v1/renderer` 下的 `touchTiming`：`maxContacts` 是读回的控制器容量，`peakContacts` 是实际同时按下的最高点数，`reportHz` 和间隔统计需连续移动采样。配置周期与实测回报率是两个指标，不能用前者代替后者。

启动默认对已核验的 GT928（固件 1060、配置 46、1024×768 且参数表指纹匹配）启用 10 点。读两次完整配置、校验通过后，只修改触点数和对应的校验与生效字段，写入后读回。失败时尝试还原；未知面板继续使用原配置。调试时用 `DSC_GT928_CONTACTS=5` 恢复已验证面板的 5 点设置，`DSC_GT928_CONTACTS=keep` 只读不改。环境变量须在板端主程序启动前设置。

## 实体屏首页

运行程序并传入 `--fb /dev/fb0` 即可显示深灰首页。中央卡片依照已启用的卡片和保存的排序显示，左右卡片预览相邻页面。点侧卡或横向滑动可换页，点中央卡片进入详情，点左下角「返回主页」退出。屏保下的第一次触摸或滚轮操作用于唤醒。

底栏固定提供「模式、网络、亮度、声音、屏保、设置」。亮度滑块支持边拖边预览，松手保存。滚轮可依次选择卡片和底栏项目，短按打开，长按返回。在首页长按一次可直接定位到底栏。进入有线或无线副屏后，可长按屏幕左上角约一秒回到首页，或在四秒内连续长按两次滚轮。

触摸驱动需向 Linux 注册直接输入设备。程序自动识别绝对坐标和单点、Type-B 多点触摸事件，默认只跟踪一根手指。可用 `T113_DESK_TOUCH=/dev/input/eventN` 指定设备，配对后的 `GET /v1/state` 用 `touchConnected` 报告实际连接状态。远程测试可向 `POST /v1/input` 发送 `{"type":"touch","phase":"down","x":0.5,"y":0.4}`，随后发送 `move`、`up` 或 `cancel`。坐标按旋转前的物理屏幕归一化到 0～1。要在电脑上预览同一渲染器，给 `--render clock` 或 `--headless` 加上 `--home`。

在底栏「设置 → 屏幕方向」可切换三种方式：**仅上下翻转**会在正横屏与倒横屏之间切换，左右侧放或平放时保持原方向；**四向自动**也支持竖屏；**已锁定**保持当前角度。重力方向稳定约半秒才翻转，手指按住期间保持画面和触摸坐标不变。打开「副屏随重力旋转」后，有线和无线副屏使用同一方向设置。方向偏好与安装校准保存在设备上。

配对后的 `GET /v1/orientation` 返回当前 `degrees` 和设置。通过 `PUT /v1/orientation` 发送 `{"automatic":true,"landscapeOnly":true}` 启用仅上下翻转，发送 `{"automatic":true,"landscapeOnly":false}` 恢复四向自动，或用 `{"automatic":false,"locked":0}` 锁定角度。更新单个选项会保留其他偏好和校准。

V2 电池版默认使用高功率策略，电池侧目标 1500 mA。配对后可用 `GET /v1/battery` 查看实测电流、功率和限流原因。启用条件见[电池与充电](BATTERY.md)。

卡片切换使用横向滑动，滑动不足一页时会回弹。实体滚轮由独立线程采样。连续正反转时，应用按顺序处理输入，正在显示的过渡结束后直接接到最新选中的页面。底栏面板、选中项、卡片详情、屏保和唤醒都有独立过渡。亮度滑块跟随手指，进入视频模式后由副屏接收端接管显示。

在 T113 启用 `--g2d` 后，显示引擎负责移动和淡出画面，LVGL 可以同时绘制下一页。2K 横屏最多在内存中保留五个最近页面的原生 RGB565 无损快照，单页压缩上限 256 KiB。连续转动或从详情返回时会先显示快照，动画结束后更新时钟、声波等实时内容。首页快照最多保留两分钟用于过渡，详情最多二十秒。更换主题、卡片、排序或同步新数据会使相关快照失效。

配对后可用 `GET /v1/renderer` 区分页面绘制和合成。`animation.firstMotionMs` 表示渲染器开始处理切换到首次提交位移的时间，`lastPreparationMs` 表示目标画面准备时间，`fromPageCache` 表示是否复用了快照。首次访问时，`preparationFrames` 和 `preparationMaxGapMs` 记录绘制新页面期间旧画面继续移动的帧数和最大提交间隔。`lastDurationMs` 和 `lastMaxGapMs` 对应目标画面就绪后的合成。面板实际扫描和物理输入延迟需要另行测量。

2K 横屏切换时，旧画面保留在正在扫描的缓冲区。新页面绘制完整后，应用一次提交新的主图层缓冲区。全量更新缓存画面时也经过这个步骤。`pageFlips` 记录提交成功次数，`pageFlipFailures` 记录驱动拒绝提交的次数，`coalescedTransitions` 记录动画期间合并的导航请求数。

## Build

All C source dependencies are vendored. Normal builds do not download anything and do not modify the existing Tina SDK.

```sh
cmake -S device -B .build/device
cmake --build .build/device --parallel
ctest --test-dir .build/device --output-on-failure
python device/tests/http_smoke.py .build/device/t113-desk
```

On Windows, use a Visual Studio CMake generator and append `--config Release` to the build and `-C Release` to CTest. The executable then lives in the `Release` directory.

Optional native features:

```sh
cmake -S device -B .build/device-full \
  -DDESK_WITH_FREETYPE=ON -DDESK_WITH_CURL=ON \
  -DDESK_WITH_ALSA=ON -DDESK_WITH_G2D=ON
```

FreeType loads the configured Unicode font from disk, with a 1 MiB glyph cache and at most 16 active font sizes. Requested sizes are normalized to 8–256px before cache lookup. A full scene uses the nearest cached Unicode size when all 16 slots are still referenced; unreferenced slots can be safely replaced between scenes. The local LVGL lifecycle patch removes a destroyed font's face ID from the FreeType manager before releasing that key. Use the bundled `assets/fonts/NotoSansCJKsc-Regular.otf` for Chinese titles and user content. Without FreeType, the renderer has Montserrat sizes 14/20/28/40/48 and LVGL's limited SimSun 16 CJK subset; arbitrary Chinese text requires FreeType.

For the existing Linux cross compiler:

```sh
export TINA_SDK="$HOME/T113S3/Tina-Linux"
cmake -S device -B .build/device-arm \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/device/cmake/tina-arm.cmake" \
  -DDESK_WITH_FREETYPE=ON -DDESK_WITH_G2D=ON
cmake --build .build/device-arm --parallel
```

Add CURL/ALSA only when their target headers and libraries are available in the SDK sysroot. The cross compiler is `arm-openwrt-linux-muslgnueabi-gcc`; desktop test executables must be built separately from ARM binaries.

The original Tina libcurl has no SSL backend even though its headers and shared library exist. For device HTTPS, use the pinned [HTTPS dependency recipe](../vendor/https-deps/README.md) and explicitly select its curl headers/library when configuring CMake. The runtime checks the linked library's SSL feature and HTTPS protocol before advertising direct stock-provider capability. Set `T113_DESK_CA_BUNDLE` to the shipped `assets/certs/cacert.pem`; the launcher does this when the bundle exists. Certificate and hostname verification remain enabled.

## Simulator

Create a random pairing token in a private file. The token must be 16–256 non-whitespace characters. It is never passed to cards or included in status responses. The example deliberately names a file instead of embedding a credential in command history.

```sh
.build/device/t113-desk --headless --width 1024 --height 768 \
  --cards cards --state .data/device-simulator \
  --token-file .data/device-token --bind 127.0.0.1 --port 17832
```

The parent of the state directory must already exist. `--headless` uses the real Lua runtime and real LVGL renderer, backed by an RGB565 buffer. It does not simulate board GPIO, ALSA capture or stock prices.

Render a standalone scene or image without starting the server:

```sh
.build/device/t113-desk --cards cards --state .data/render-state \
  --width 1024 --height 768 --scene clock
.build/device-full/t113-desk --cards cards --state .data/render-state \
  --width 1024 --height 768 --render ai-usage --output usage.ppm \
  --font assets/fonts/NotoSansCJKsc-Regular.otf \
  --snapshot protocol/demo-snapshot.json
```

Demo snapshots retain their `demo` annotation. `--snapshot` is an explicit rendering fixture input; normal runtime startup loads the persisted real snapshot or unconfigured defaults.

## Device startup and display ownership

On the repaired board, the existing native display kernel and LT8911 bridge initialization must already have established the panel. The runtime then uses `--fb /dev/fb0`, reads the actual dimensions and validates RGB565 layout. `--gpio` enables PE10/PE2/PE11 polling. Native startup claims PWM7 on PD22 for the two TPS61187 backlight drivers. The PWM period is 50,000 ns (20 kHz). Brightness and the idle clock use the same period and set the high time to 500 ns per percentage point. The runtime releases PWM7 on exit.

Pass the matching ARM receiver to `tools/make_device_release.py --receiver PATH` to keep wired and wireless display modes at 20 kHz. The mode adapter prefers `bin/side-screen` in the package and falls back to the executable in the board's existing side-screen directory. Both use the saved settings and pairing files in that directory.

The optional G2D backend requires DESK_WITH_G2D. Card mode uses display channel 1, layer 1 for RGB565 scanout. When channel 0 is free, transitions use its layer 0 for blending. If another producer occupies that channel, navigation uses an opaque slide on channel 1, layer 2. Two 6 MiB DMA surfaces alternate at 2048 × 1536. A cached RGB565 working frame and a 256-row LVGL draw strip hold pending edits. Wired and wireless display modes return the hardware layers to the receiver. Devices without G2D use the framebuffer path.

While the opaque native desktop is active, the backend saves and disables the fully covered legacy fbdev layer (channel 1, layer 0). This avoids fetching a second full-resolution RGB565 frame on every scanout. It accepts only the verified legacy-address layer with matching screen geometry, restores its original address configuration before handing off to video, and suppresses it again on return to cards. `/v1/renderer` reports `backgroundLayerSuppressed`. Output health counters are not interchangeable: the manager's `err[...]` counts updates outside its safe period, whereas the LCD `err:` counter records the device status check. Neither alone proves the cause of a visually observed flash.

The carousel follows a horizontal drag one-to-one over the first 96 logical pixels, then applies resistance. With two to nine enabled cards, each page indicator has a 44 × 44 logical touch target. The wider indicator marks the selected card. Tapping another indicator goes directly to that card. When several encoder steps arrive during a transition, the compositor can finish the current blend within another 50 ms of its next tick and continue toward the latest selection.

At native resolution the carousel retains up to twelve losslessly compressed page snapshots and two recently used carousel widget groups in RAM. Each snapshot holds at most 256 KiB of pixel runs, bounding the pixel cache at 3 MiB. This accommodates the built-in home pages and several recent detail views. Once a transition settles, the renderer checks live data against the visible snapshot. Matching pixels stay on screen. Changed nodes invalidate both their old and new bounds, and an incompatible layout requests a full repaint. The renderer endpoint reports these paths as `validatedRestores`, `damageOnlyRestores` and `retainedDeckHits`.

FreeType font sizes share a reference-counted face for the same file. Glyph caching remains keyed by size, and destroying a size releases the face only after its last user is gone. This lets mixed-size Chinese labels reuse their font data during page construction.

The T113 animation worker follows the display driver's `VSYNC0` kernel events. It enables events during playback, uses a bounded wait, and falls back to timed submission if synchronization is unavailable. The renderer endpoint reports `vsyncFrames` and `syncTimeouts` for the last transition. Normal page changes target 240 ms and repeated changes 180 ms. Queued navigation has a 4 ms coalescing window after the current transition ends. The dock selection uses an independent spring with continuous position and velocity when retargeted.

Dock panels open with a bottom-anchored lift, 94–100% scale and fade (220 ms), reversing on close (170 ms). A card expands from its home rectangle into the detail view (280 ms), then shrinks back on return (230 ms). These effects reuse native snapshots and the independent display scaler. The renderer reports `geometryEffect` and `opening`. The Tina SDK's bulk layer setter incorrectly walks consecutive DMA layer records for non-adjacent configurations; owned layers are submitted individually, backdrop first, to avoid showing an old buffer. The carousel retains its geometry and pixels outside a popup's bounds.

The AI usage home preview embeds the same Lua trend scene as its detail page, with 7-day and 30-day selectors. Daily bins use the source time zone and combine records with matching dates. A shorter or stale source window is labeled explicitly and omits an unsupported daily average.

The runtime shares `/tmp/lv-native-display.lock` with the existing side-screen implementation. With no `--legacy-helper`, wired/wireless mode requests return HTTP 501 with an explicit `unsupported` error. A configured absolute executable receives exactly one argument: `cards`, `wired`, or `wireless`. It must stop/start the existing service and return success after the ownership transition. No shell command comes from an HTTP request. Mode changes deactivate the G2D layer, close the three-line GPIO handle, release PWM/display ownership, invoke the helper and restore ownership on return to cards. The original `--gpio` preference is retained; returning to cards or rolling back a failed transition resets the decoder and schedules a fresh handle acquisition on the next input poll. A helper must be idempotent and complete within five seconds.

## Card execution contract

Cards export a module with `render(ctx)` and optional `on_event(ctx, event)`. Global callbacks are also supported. Every invocation receives a fresh Lua 5.4 VM; persistent behavior must return a JSON object from `on_event`. Returning nil leaves state unchanged. State writes occur only when the serialized object changes.

Limits are 128 KiB source, 4 MiB Lua allocations, 200,000 Lua instructions per invocation, 64 KiB explicit card state, 16 levels of returned JSON nesting, 256 scene nodes and 512 samples per chart node. Card state requires `storage.state`. Data fields are injected only for declared permissions. There is no `os`, `io`, `require`, `package`, `debug`, `load`, `dofile`, coroutine access, `pcall` or `xpcall`.

Lua pattern matching runs inside native C and cannot be bounded by a Lua instruction hook. SDK v1 therefore limits `string.find`, `match`, `gmatch` and `gsub` to literal patterns, with input at most 65,536 bytes and pattern at most 256 bytes. The metacharacters `^$()%.[]*+-?` are rejected. `string.find` accepts them when its fourth argument is Lua-truthy (`plain` mode). Bounded literal `gsub("T", " ")` is supported. Embedded NUL bytes do not bypass the check.

`ctx.now` includes the offset for the selected IANA zone at that instant. `ctx.timeZone` is its identifier, `ctx.timeZoneCity` its display label and `epochSeconds` UTC Unix time. The on-device setup and Settings → Desktop pickers work offline. Run `tools/generate_time_zones.py` and then `tools/pack_time_zones.py` to refresh the shared catalog and ARM lookup tables. Time continues from the Linux system clock while disconnected. Context includes theme, locale, settings, explicit state, dimensions, focus and authorized data.

The six scene types are text, rect, line, progress, sparkline and bars. Text `x/y` is the top-left corner; width/height defines its wrapping region and align operates within that width. Progress uses 0–1. Charts use actual provided samples; no sample history is generated to imitate real data. Grid mode shows the active page of up to four cards and reserves 63 nodes plus one background per cell to stay within the 256-node composite limit.

Rotate changes the active card until focus is entered. Click enters focus; subsequent click/rotate events go to the selected card. Hold/back exits focus. GPIO uses the existing quadrature sequence, 25 ms switch debounce and 700 ms hold threshold. HTTP input uses the same path. The renderer applies 0/90/180/270 degree rotation and schedules refresh according to each card's refreshMs and the FPS cap. The Chinese status guidance scales with display width and uses the configured Unicode font; at 2048px it requests a 36px font and reserves at least a 72px bar, increasing the height if font metrics need more room.

## HTTP and persistence

Port 17832 implements the shared `protocol/types.ts` endpoints. Only `GET /v1/health` is public. All other reads and every mutation require `Authorization: Bearer <configured token>`. HTTP is the management transport; the existing video TLS protocol remains a separate subsystem. The server has four nonblocking connection slots, a 1 MiB body limit, an 8 KiB header limit and five-second client deadlines. Chunked transfer and pipelining are rejected. It does not expose a wildcard browser CORS policy.

Packages are validated, compiled and rendered in the sandbox before one atomic `bundle.json` replaces the installed package. Same-ID built-in updates are accepted and retain the built-in deletion protection. DELETE writes a persistent tombstone for custom packages. Settings, state, data snapshots and provider credentials use temporary file, flush/fsync and atomic replace; Linux files are created with mode 0600 and state directories with mode 0700.

`PUT /v1/data` updates computer-owned usage and conversation summaries. Device system/audio data is retained. A configured device stock provider retains its own quotes; an empty computer quote array also retains existing real cached quotes. Leaving demo mode clears demonstration quotes. On restart, previous current usage/quotes become cached; microphone/system values start unavailable until sampled again. A computer snapshot becomes cached after 120 seconds without a fresh upload.

`PUT /v1/integrations/alphavantage` accepts `{apiKey, symbols}` under token authentication. The key is stored only in `integrations-private.json`, never returned by GET or passed into Lua. With CURL enabled, the device polls the HTTPS GLOBAL_QUOTE endpoint through the nonblocking multi interface. All configured symbols share **one request per hour**, rotating through the list, for about 24 requests per day from this device. [Alpha Vantage currently documents 25 requests per day for its standard free service](https://www.alphavantage.co/support/); other clients using the same key also consume that allowance. The hourly deadline and next symbol index are atomically committed to `provider-budget.json` before a request is sent, so an ordinary restart or clock rollback cannot create a burst. HTTP 429 or a recognized official quota notice defers further requests for 24 hours, and that delay also survives restart. Only observed prices are appended to history, which persists independently of computer synchronization. Provider errors keep previous prices marked cached, or show error if none exists. No key yields unconfigured; a build without CURL cannot fetch quotes.

`--audio <ALSA capture name>` enables real mono S16_LE/48 kHz capture when ALSA is compiled in. RMS, peak and eight frequency bands come from sampled microphone data. Without a configured/open capture device the source stays unavailable. Linux system values are read from procfs/sysfs; the Windows simulator reports its own host's measured system values.

## Verification and source provenance

`tests/runtime_tests.c` covers permissions, time zone offsets, module/global callbacks, integer roundtrip semantics, memory/instruction limits, literal-only string operations, cyclic output, input nesting, traversal rejection and all six LVGL node types. `tests/http_smoke.py` launches a separate temporary simulator and exercises the installed built-in cards (including the AI task monitor), authenticated reads/writes, bad-package rejection, event state, restart persistence, unsupported legacy mode and custom removal. It never uses a board or an existing state directory.

FreeType builds also run `freetype-render-regression`: 48 oversized-text frames, 17 simultaneous requested sizes, 21 actual built-in card switches and native-width Chinese status guidance. Linux builds run `mode-resource-handoff` with pipe descriptors and a temporary mock helper; it checks GPIO release, reacquisition intent and failure rollback without opening GPIO, framebuffer or PWM devices.

`provider-budget-restart` injects time and restarts the state object to verify the shared hourly reservation, persisted symbol rotation, quota backoff and rejection when persistence fails. It does not initialize curl, contact a provider or use an API key.

`vendor/sources.json` records Lua 5.4.9's official SHA-256, LVGL 8.1.0's SDK archive commit, cJSON 1.7.19's immutable upstream commit and per-file hashes, and the historical T113 UAPI source. Upstream licenses are retained beside the source. The vendor scripts are optional source-reproduction tools; the normal build consumes the checked-in files.
