<div align="center">

  <p>
    <b>English</b> &nbsp;&bull;&nbsp; <a href="README.ru.md">Русский</a>
  </p>

  <br/>

  <img src="docs/assets/logo.png" alt="Antigravity" width="88" height="88" style="border-radius: 20px;" />

  # Antigravity for Android

> [!WARNING]
> **Проект временно приостановлен на несколько месяцев из-за занятости разработчика.**  
> *(Project is temporarily on hold for several months due to developer workload).*

**Autonomous AI development environment running natively on Android & ARM64.**

  [![Android](https://img.shields.io/badge/Android-7.0%2B-3DDC84?style=flat-square&logo=android&logoColor=white)](https://android.com)
  [![Arch](https://img.shields.io/badge/ARM64-v8.0--A%2B-blue?style=flat-square)](https://arm.com)
  [![Release](https://img.shields.io/badge/Version-2.4.1-blueviolet?style=flat-square)](https://github.com/werdio325-png/antigravity-android/releases)
  [![License](https://img.shields.io/badge/License-Apache_2.0-orange?style=flat-square)](LICENSE)

  <br/>

  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/hero_dark.png">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/hero_light.png">
    <img alt="Antigravity Interface" src="docs/assets/hero_dark.png" width="100%" style="border-radius: 12px; border: 1px solid rgba(128,128,128,0.2);" />
  </picture>

</div>

---

### Overview

**Antigravity for Android** brings autonomous agentic coding directly to mobile hardware.

No PRoot, chroot, or virtualization overhead. Antigravity runs **bare-metal inside native Android userspace (Bionic)**, unleashing the full read/write speed of UFS storage and physical CPU cores. Driven by Gemini models, the agent inspects repositories, authors code across multiple files, compiles binaries, and runs tests completely on-device.

---

### Highlights in v2.4

* **Modular Core:** Clean separation into 6 standalone subsystems (`modules/*`) with independent test suites.
* **Native Splash:** Canvas-based dot animation saving ~40 MB RAM with instant startup.
* **Desktop Mode:** Instant toggle in Appearance settings for tablets, external keyboards, and Samsung DeX.
* **Universal ARMv8.0-A Support:** Built-in transparent atomic & SIMD emulation (`liblse_compat.so`) for older CPUs.
* **Background Micro-Daemon:** Ultra-lightweight `agy-daemon` (<10 MB RAM) with cron scheduler, file watcher, and AI task queue.

---

### What's New in This Fork (vs. Upstream & Parent)

Summary of features, security hardening, and performance work added in `algomancerx/antigravity-android-upstream` relative to [`werdio325-png/antigravity-android`](https://github.com/werdio325-png/antigravity-android) and [`HuHguZ/antigravity-android-upstream`](https://github.com/HuHguZ/antigravity-android-upstream):

#### Core & Mobile UI Features
* **v2.40.0 Lockstep Core & Web UI:** Upgraded core + frontend with **Conversation Forking**.
* **Deep Links (`DeepLinkActivity`):** Launches prompts directly via `antigravity://open?prompt=<text>` with strict `host="open"` filtering so OAuth callbacks stay isolated.
* **Touch Reading & Media Controls:** Floating **scroll-to-top button** (`scroll_top.js`) and **lightbox pinch-to-zoom / double-tap zoom** (`image_zoom.js`) in `mobile_bridge.js`.
* **Context-Aware Extra-Keys Bar:** Gated to show only when the terminal is active/focused (`setTerminalActive`).
* **Native Settings Card:** Android Tools card styled with native theme tokens and expanded host matching (`Appearance`, `Application`, `General`, `Preferences`, `System`).
* **Side-by-Side Branch APKs:** Builder/CI derives a distinct package ID per non-`main` branch for installing test builds alongside `com.agy`.

#### MCP, Runtime & Security Hardening
* **Native `github-mcp-server`:** Downloads/installs the native binary with `/etc/resolv.conf` → `etc//resolv.conf` patching and `.resolv.stamp` caching.
* **Browser Vault Blocklist:** `agy-mcp-browser` blocks password-manager vault domains (covered by `env/tests/test_mcp_browser.py`).
* **Gateway Auth:** `SystemGatewayServer` enforces per-session `X-AGY-Token` auth (`logs/gateway.token`, mode `0600`) and rejects requests with an `Origin` header.
* **Sidecar & WebView Fixes:** `LoopbackSidecarProxy` preserves HTTP keep-alive connections after EOF and strips conditional cache headers; `AppHtmlInjector` enables `'wasm-unsafe-eval'` in CSP `script-src`; improved `openssl`/`libcrypto` handling for Node.js & Swarm sidecar.

#### Startup & Runtime Performance
* **Faster Cold Start** *(measured on-device via `StartupPerf` on `com.gravity.feat`)*:
  * `coreReady`: `+2,279 ms` → **`+1,205 ms`** (**−47%**)
  * `webUiReady`: `+6,521 ms` → **`+4,892 ms`** (**−25%**)
  * Driven by early `CoreServerService` + `CoreProcessSupervisor` launch, async warm `NetworkConfigWriter` (skipping unchanged `fsync()` writes), `.agy-bridges` (`BRIDGE_FORMAT = 6`) and `.onboarding-seeded.stamp` warm caches, guarded `/proc` orphan scanning, raw TCP pre-check before TLS in `CoreReadyProbe`, deferred `agy-daemon start`, and monotonic `StartupPerf` phase logging.
* **Faster `pkg` (~5.6–7.6×)** *(measured vs. `com.agy` baseline)*:
  * `pkg list`: `0.912 s` → **`0.164 s`** | `pkg search curl`: `0.929 s` → **`0.122 s`**
  * Single-pass `.deb` extraction (`deb_extract_and_list`), stale-only TSV rebuilds (`index_ensure_tsvs`), `db_sync_dpkg` stamp caching, and fewer subprocess forks.
* **Runtime Efficiency:** `agy-notify` `SystemGatewayServer` HTTP fast-path + cached sync stamps, `agy-fix-paths` single-pass Python rewriter, `EventBroker` in-process `file_sink.py` fast-path, cached `LocalAssetServer` canonical `webDir`, removed redundant WebView `LAYER_TYPE_HARDWARE` offscreen FBO copy, and `GOMAXPROCS=4` cap on >4-core big.LITTLE SoCs.
* **`liblse_compat` Improvements:** HWCAP/`/proc/cpuinfo` preload gating, accurate `acq`/`rel` ordering, and lazy binary rewriting in `env/liblse_compat/liblse_compat.c` *(prebuilt `liblse_compat.so` rebuild pending for ARMv8.0-A devices)*.

---

### Key Features

* **Autonomous Agent:** Plans tasks, edits code across project trees, executes shell tools, and fixes build errors.
* **Elevated Control (Shizuku):** Direct ADB-level operations (`uid=2000`) without root for package installs and system diagnostics.
* **Built-in `pkg` Manager:** Fast package manager installing development runtimes (`git`, `python`, `node`, `clang`) from Termux repos.
* **Adaptive Viewports:** Seamless touch-first mobile UI with optional desktop layout.
* **In-Place Upgrades:** Consistent keystore guarantees updating APKs without losing sessions or workspace data.

---

### Quick Start

1. **Download APK** from [Releases](https://github.com/werdio325-png/antigravity-android/releases):
   * `antigravity.apk` — standard release (original Google account checks).
   * `antigravity-region-bypass.apk` — release with account eligibility check bypass.
2. **Grant Storage Permission** (`All Files Access`). *(Optional: enable Shizuku for ADB access)*.
3. **Install Runtimes** via terminal or agent:
   ```bash
   pkg update && pkg install git python nodejs
   ```

---

### Building & Testing

```bash
# Build standard release APK (dist/antigravity.apk):
bash build.sh

# Build release APK with region bypass (dist/antigravity-region-bypass.apk):
bash build.sh --region-bypass

# Run all test suites:
bash test_all_modules.sh
```

---

### Repository Structure

```text
antigravity/
├── config/             # App constants, environment paths, and AI rules
├── modules/            # Decoupled core modules (v2.4+)
│   ├── core/           # Binary unpacking, glibc loader, shims, SHA-256 manifest
│   ├── patches/        # Binary patch engine (syscall emulation, resolv, SIGILL)
│   ├── io/             # High-performance I/O Bus: event broker, FIFO pipes, sockets
│   ├── env/            # Path resolver, diagnostics, Flight Recorder logs, CLI
│   ├── builder/        # Gradle-free APK builder (javac, D8, aapt, zipalign, apksigner)
│   └── runner/         # Standalone runtime preparation, port probe, E2E tests
├── app/                # Android host app (native splash, WebView, system bridges)
├── web/                # Local web frontend, desktop mode toggle, themes
├── env/                # Bionic userspace, Termux overlay, pkg manager, liblse_compat
├── docs/assets/        # Screenshots, banners, and diagrams
├── build.sh            # Root APK build script
└── test_all_modules.sh # Test suite for all 6 modules
```

> [!TIP]
> Each module in `modules/`, `app/`, `web/`, and `env/` includes its own dedicated `README.md` with in-depth technical documentation.

---

<div align="center">
  <sub>Licensed under the <a href="LICENSE">Apache 2.0 License</a></sub>
</div>
