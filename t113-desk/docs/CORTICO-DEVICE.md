# Cortico native device agent

Hardware update, 2026-12-05: the current C core and its injected-model integration tests have now executed on the physical T113-S3. Device configuration, local state and the missing-credential guard were also exercised through authenticated HTTP. No real model credential was configured and no cloud conversation was tested. The deployment was temporary RAM staging, not a new persistent firmware release. The older “deferred” statements below describe the earlier development round.

DSC adapts selected concepts from the MIT Cortico framework into a bounded C99 device runtime. The agent control loop is intended to execute on the T113, with remote model inference through the explicitly configured cloud service. The PC manages configuration and displays state; the character appears only on the physical device screen.

This is **not** the complete TypeScript/Node Cortico runtime, and **not** the complete Coopanion application. It does not bring Electron, Cormini's Git workspace, ASR model downloads, computer-use automation, or dynamic plugin execution onto a 128 MiB device. Native local tests do not establish that an ARM package has been built, deployed, or verified on a physical board. ARM/VM deployment and real model requests remain deferred in this development round.

## Source and license

The fixed source is [Pal-AI-Lab/Cortico `2b18fd247783e0c59c189d1a303678910579e288`](https://github.com/Pal-AI-Lab/Cortico/tree/2b18fd247783e0c59c189d1a303678910579e288). Exact MIT `bus.ts`, `types.ts`, `loop.ts` and Cormini `workspaceTools.ts` are stored in [`vendor/cortico-reference`](../vendor/cortico-reference/README.md), together with the original MIT license, copyright and SHA-256 manifest. The native code is maintained separately; no AGPL Coopanion source is included in this reference bundle.

The character renderer is separate from the agent framework. A character resource's license does not determine the framework license, and the framework's MIT license does not grant rights to third-party Coopanion character textures. The existing whale prototype is not represented as Coopanion's original Coo or a complete Coopanion port.

## Native split

| Layer | Responsibility | Explicit exclusions |
| --- | --- | --- |
| `device/include/desk_agent.h`, `device/src/agent.c` | Bounded event queue, active-run state, tool-call validation and paired receipts, isolated revisioned memory | Node, arbitrary filesystem tools, subprocesses, dynamic code/plugin loading |
| `device/src/companion.c` | User-triggered HTTPS scheduling, request budgeting, persona/context, explicit tool allowlist and device policy | Arbitrary provider URLs, automatic paid wakeups, model keys in tool context |
| `device/src/renderer.c` | Persistent physical-screen top layer and bounded animation/bubbles | PC floating windows, competing with legacy video display ownership |
| Desktop manager and authenticated device HTTP | Explicit configuration/key synchronization, status and history management | Hidden migration of production credentials or unpaired device control |

The core callback contract separates **validation** from **execution**: every tool call in an assistant message must pass structural and policy validation before any executes. A structurally invalid batch has no tool effects. Execution failures produce matched error receipts; tools already committed earlier in a structurally valid batch are not rolled back. Cancellation must stop the active network request and prevent subsequent tool execution or automatic continuation. Request IDs and tool call IDs must not be reused to replay side effects.

The integration caps the full turn at 120 seconds and encoded model context at 64 KiB. The core API caps a run at four reply rounds and eight tool calls; the fourth reply must be final text rather than more tool calls. The integration may impose a lower user-configured round limit. Its FIFO holds at most four 1024-byte UTF-8 events; individual tool arguments are at most 4096 bytes and an encoded tool result at most 32768 bytes. Public chat history contains conversation messages; internal assistant tool-call/role=tool receipt records belong to the bounded run context and must not be mixed into ordinary UI history. Tool results are untrusted data, not system instructions.

## Policy and persistence

Agent mode, device tools and memory tools are separate explicit controls in `protocol/companion.ts`. Older configurations without these fields must migrate to safe defaults; a text-only conversation remains available when agent mode is off. Disabling a tool class must remove it from advertised schemas **and** reject attempts to invoke it, including model-supplied calls not present in the request schema.

Workspace memory is restricted key/value data, not a pathname-based API: at most 16 entries, keys of 1–32 ASCII letters/digits/underscore/hyphen, UTF-8 values up to 1024 bytes, and a 32768-byte atomic `agent-memory.json` file. Expected safe-integer revisions prevent stale writes. Invalid memory state must not be silently replaced. Managed API-key files, TLS settings and pairing-token files are outside the tool context and memory list. Memory values are user/model text; the schema does not attempt to recognize arbitrary secrets pasted into that text, so the tool description and UI must tell users not to store credentials there. The core supports `memory_list/read/write/delete`; external authorization is required even for these built-ins. Administrative clear is a separate management API. The integration's intended device allowlist is `get_time`, `screen_status`, `list_cards`, `show_card`, and `set_brightness`; the latter two mutate device state only after the device-tool permission is enabled. No generic shell, arbitrary HTTP, filesystem access, firmware changes or plugin installation tool is part of this slice.

The existing fixed DeepSeek endpoint/model, `thinking:{"type":"disabled"}`, TLS peer/host validation, no redirects, deployment CA bundle, response limits and per-day budget remain applicable. Each actual model request—including a tool follow-up—must consume its own persisted budget reservation before CURL starts. A tool loop may not bypass the daily budget by treating multiple model calls as one user message. The 10-second cooldown applies to new user requests; internal follow-ups are allowed without that cooldown, but each still consumes one of the 60 UTC-day requests. Agent mode uses max_tokens 1024 per hop (text-only remains 512), with thinking explicitly disabled. See [`device/COMPANION.md`](../device/COMPANION.md) for transport, credential and display details.

## Reproducible local verification

Use a new build directory and isolated state. The following commands build the native Windows simulator without live HTTPS and run the registered C tests; they do not install dependencies, contact a model, or alter the completed desktop 0.5 release bundle:

```powershell
cmake -S device -B .build/device-agent-win -DDESK_WITH_CURL=OFF -DDESK_WITH_FREETYPE=OFF
cmake --build .build/device-agent-win --config Release --parallel 4
ctest --test-dir .build/device-agent-win -C Release --output-on-failure
```

Acceptance evidence must separately report: core unit tests; injected model/tool-loop tests; authenticated loopback HTTP tests; CURL-enabled branch compilation; and any real HTTPS/ARM/board checks. A no-CURL simulator must report cloud unavailability, rather than make a simulated answer appear to be a real provider response. Synthetic credentials and responses must be labeled as such. Do not put API keys in test output or test command arguments.

The required integration checks are: bounded queue/round/call/response limits; full-batch validation before side effects; paired receipts and duplicate call rejection; denied tools never executing; cancellation discarding pending events and follow-ups; persisted budgets for every cloud hop; memory path-like key rejection/revision conflict/corrupt-state preservation; and no credential in model body, public history, status or memory output.

## Deployment procedure — documentation only, not performed this round

1. Build with the existing ARM toolchain and the project's pinned CURL/TLS, LVGL and optional FreeType libraries. Keep native output in a new versioned staging directory; do not overwrite desktop 0.5 artifacts. Check ELF architecture, shared-library resolution and the HTTPS/asynchronous-DNS feature set before transfer.
2. Stage the runtime as `bin/t113-desk`, its required `lib/`, `cards/`, font and CA assets, and `deploy/start-desk.sh` using the existing device packaging workflow. The device binary name and state compatibility paths remain unchanged.
3. On an already initialized panel environment, the existing launcher supports:

   ```sh
   T113_DESK_STATE=/mnt/UDISK/dsc-agent-test-state \
   T113_DESK_BIND=127.0.0.1 \
   sh /path/to/staged/deploy/start-desk.sh
   ```

   This creates an isolated state directory with restrictive umask, sets library/font paths and inherits `T113_DESK_CA_BUNDLE` from the staged CA file. A remote manager requires an explicitly selected reachable bind address and the existing bearer pairing token; do not publish a token or start an unauthenticated listener.
4. Check health/capabilities and default-disabled state first. Configure the device key explicitly through the manager, then enable only the intended agent/tool controls. First verify read-only status and a bounded synthetic/local tool path; a real cloud request is a separate intentional action that may incur provider cost.
5. Hardware acceptance must measure display continuity through card/grid/clock/off/video mode changes, cancellation responsiveness, CPU/RAM under maximum bounded context, request failures, CA validation and restart persistence. Only after these checks may the result be described as verified on the T113 board.

## Current evidence status

Verified locally on 2026-12-04. This development snapshot targets desktop `0.6.0-preview.1` and device source/API `0.5.0-preview.1`; the desktop preview packaging is a separate release-owner task and is not declared complete here. No new ARM binary is implied by the device source version.

| Check | Actual result | Evidence |
| --- | --- | --- |
| MIT reference-file byte lengths and SHA-256 | 5/5 matched the fixed upstream commit | `.build/coopanion-research/reference-verification.json` and `vendor/cortico-reference/provenance.json` |
| Complete local CTest run | **7/7 passed**, including the new core/integration and existing device regressions | `.build/device-cortico-win/ctest-cortico.xml`; `.build/device-cortico-win/Testing/Temporary/LastTest.log` |
| `cortico-native-core` | Passed in the final CTest run | Same XML and CTest log |
| `cortico-companion-integration` | Passed using injected no-network model replies | Same XML and CTest log |
| Request-body allocation failure injection | All 405 allocation-failure positions plus healthy recovery passed | Integration test output in the same log |
| Production no-CURL executable, authenticated loopback HTTP | **14/14 passed**: authentication, agent config independent of overlay, explicit HTTPS unavailability, real local memory read/clear/restart, corrupt-file preservation | `tools/qa_cortico_http.py`; `.build/cortico-http-vd21f_tj/report.json` |
| CURL-enabled branch object compilation | Passed with the existing CURL headers; compilation only, no provider request | `.build/companion-curl-syntax/compile-cortico.log` |
| Desktop management validation | Six targeted Rust checks passed; TypeScript and fixture-driven UI checks passed | UI evidence: `output/playwright/cortico-agent/browser/report.json`; Rust/TypeScript results reported by their owning agents |

The integration test actually checks three tool calls and paired receipts (card selection, brightness and memory), follow-up budget reservations, persisted memory/restart, permission denial, unknown `memory_*` mixed-batch rejection without preceding side effects, replay boundaries, cancellation preventing continuation, and the last round omitting tools. Partial request-body allocation failure returns no request rather than sending a partially serialized tool conversation; a successful result must match the complete baseline. Release assertions remain enabled in these test executables.

To reproduce only these two new checks after building:

```powershell
ctest --test-dir .build/device-cortico-win -C Release -R "cortico-native-core|cortico-companion-integration" --output-on-failure
```

These are new native agent tests, not a relabeling of earlier text-only companion tests. The C integration uses synthetic model replies; the HTTP checks exercise the real local no-CURL executable and isolated persistent files. The browser evidence uses fixtures, not a physical device. CURL object compilation establishes that the enabled branch compiles, not that TLS or a remote model call succeeded. No live cloud, VM, ARM or physical-board result is claimed. These results must not be presented as a completed preview release or hardware qualification.
