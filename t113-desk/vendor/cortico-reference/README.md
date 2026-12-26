# Cortico MIT reference sources

These are exact reference files from [Pal-AI-Lab/Cortico](https://github.com/Pal-AI-Lab/Cortico), commit `2b18fd247783e0c59c189d1a303678910579e288`, licensed under MIT, Copyright (c) 2026 Phantivia. The complete license is retained in `LICENSE`; `provenance.json` records each file's upstream URL, byte length and SHA-256. No files from the AGPL-licensed Coopanion application are included here.

The files are intentionally **not** a complete or runnable TypeScript package. They are not compiled, imported, or executed by the device build. The device implementation is a bounded native C99 adaptation of selected event, tool-receipt and workspace-isolation ideas, not a complete Cortico runtime or complete Coopanion application.

| Exact source | Reference purpose | Native scope |
| --- | --- | --- |
| `src/core/bus.ts` | Ordered event delivery, explicit pause/preemption ownership | Bounded native FIFO; cancellation belongs to the active run. No full trigger/gate scheduling system. |
| `src/core/types.ts` | Event/tool contracts, explicit lifecycle and result types | Small C API and fixed allowlisted JSON tool schemas. No dynamic World/plugin loader. |
| `src/core/loop.ts` | Model/tool loop, paired call/result records, turn boundaries | Limited rounds/calls, explicit cancellation and receipt pairing. No automatic context handoff, subagents or general persistent sessions. |
| `bots/cormini/persona/workspaceTools.ts` | Workspace confinement and bounded memory operations | Restricted key/value memory with revision checks. No general file, directory, glob, grep, move or shell tools. |

Changes to upstream files are not made in this directory. Native adaptation code and integration are maintained separately under `device/`. Preserve this license and source provenance when distributing substantial adapted portions. Original reference files retain their own imports for traceability; missing imported modules are deliberate because this is an audit/reference bundle.

See `docs/CORTICO-DEVICE.md` for architecture, local verification and the distinction between local native tests and hardware/cloud validation.
