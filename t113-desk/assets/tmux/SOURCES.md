# tmux 2.9a ARMv7 compatibility runtime

Set `DSC_TMUX` to this directory's absolute `run-tmux` path and make that file
and `usr/bin/tmux` executable on Linux. The launcher sets its own private library
and terminfo paths, then executes tmux with the original argument array. The
caller controls the socket/session arguments; no server is started by copying
these files. Example for the existing temporary test installation:

```sh
DSC_TMUX=/tmp/dsc-management-deps/tmux-compat-2.9a/run-tmux
"$DSC_TMUX" -V
```

This is an older compatibility build, not the latest tmux. Official OpenWrt
19.07.10 packages for `arm_cortex-a7_neon-vfpv4` supply tmux 2.9a-1,
libevent2-7 2.1.11-1, ncurses/terminfo 6.1-5. Package files were checked against
their SHA-256 values in the official HTTPS Packages indexes; no independent
signing-key verification is claimed. See `packages-manifest.json` for origins
and hashes. Only the necessary runtime files are included. The system's existing
musl ARM hard-float loader, libc and libgcc_s remain prerequisites.

Matching source archives were verified against official OpenWrt recipe hashes:

| Source | SHA-256 |
| --- | --- |
| [tmux-2.9a.tar.gz](https://sources.openwrt.org/tmux-2.9a.tar.gz) | `839d167a4517a6bffa6b6074e89a9a8630547b2dea2086f1fad15af12ab23b25` |
| [libevent-2.1.11-stable.tar.gz](https://sources.openwrt.org/libevent-2.1.11-stable.tar.gz) | `a65bac6202ea8c5609fd5c7e480e6d25de467ea1917c08290c521752f147283d` |
| [ncurses-6.1.tar.gz](https://sources.openwrt.org/ncurses-6.1.tar.gz) | `aa057eeeb4a14d470101eff4597d5833dcef5965331be3528c08d99cebaa0d17` |

Recipes: [tmux](https://github.com/openwrt/packages/blob/openwrt-19.07/utils/tmux/Makefile),
[libevent](https://github.com/openwrt/openwrt/blob/v19.07.10/package/libs/libevent2/Makefile),
[ncurses](https://github.com/openwrt/openwrt/blob/v19.07.10/package/libs/ncurses/Makefile).
Full source archives and original packages are retained in the build workspace
at `.build/device-management/deps`; they are not duplicated in the runtime.

`licenses/` contains ISC/per-file tmux notices, BSD-3-Clause libevent notices,
and the ncurses MIT-style license. Executable code has not been modified.
Original package symlinks were materialized as identical file content to allow
Windows staging.

Validated on the existing Tina ARMv7/musl device on 2026-12-06: `tmux -V`,
isolated socket, detached session creation/listing and client/server cleanup.
The main display application, boot configuration and system libraries were not
modified by those tests. Use a DSC-specific socket (such as `-L dsc-managed`)
and explicit reviewed configuration; do not attach to an unrelated tmux server.
