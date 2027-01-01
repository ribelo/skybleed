# skybleed

[![CI](https://github.com/ribelo/skybleed/actions/workflows/ci.yml/badge.svg)](https://github.com/ribelo/skybleed/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

![skybleed live pure-Blood Wayland reflex demo](assets/hero-demo.webp)

*Live headless `argos` + `skybleed eval` run: 193 continuous `desktop.path` points and 4 live clicks inside Chromium over pure-Blood `wl_shm` Wayland with zero API calls.*

### Why two thresholds matter ([`docs/phase0-eval.md`](docs/phase0-eval.md))

Asking local `d1-2B` to locate an absent `"Close pull request"` button boxed the browser window's close button at `found = 0.94, confidence = 0.61`. Gating on `found >= 0.50` alone produced **7/300** absent-target false positives (max FP confidence `0.753`). Requiring **`found >= 0.90 && confidence >= 0.80`** dropped absent-target false positives from **7/300 -> 0/300** while keeping **89.5%** of concrete grounding calls local (~100 ms, $0) before escalating to `d1.3-ultra`.

Blood-native god-mode MCP & CLI desktop reflex runner with an embedded pure-Blood [PsychoScript](https://github.com/anomalyco/psychoscript) TypeScript VM. Drives Liquid AI decision models (`d1-2B` local CUDA sidecar, `d1.3`, `d1.3-ultra`) or any OpenAI-compatible vision endpoint (`--local auto` / `--offline` with Ollama, llama.cpp, LM Studio, or OpenRouter).

- **99.5% concrete box hit** (2.0 px median error) on 210 real 1280x800 Chrome/Electron/GTK4/Qt6/foot frames, **0/300** absent-target false positives at `found >= 0.90 && confidence >= 0.80`, and **0.0%** 2-image `noul` false positives ([`docs/phase0-eval.md`](docs/phase0-eval.md)).
- **89.5% local cascade** (~100 ms, $0) via `d1-2B` -> `d1.3-ultra`, or run 100% offline with `--local auto --offline` against Ollama/LM Studio.
- **Zero-API-key direct execution:** `desktop.*` PsychoScript and direct coordinate/key/path commands run with unset API keys, zero model calls, and zero external planner.

Status: **0.2.0 experimental**. Built and tested with Blood `0.0.24` on `x86_64` Linux (**253** uncached & memory-scrubbed native tests, **0** `skybleed` lint findings). Offline `nix build` release binary is **12.4 MB** (`12,443,472` bytes / `11.9 MiB`), linking only `libc.so.6` and `libm.so.6` (zero `libwayland`, zero `grim`/`wtype`/`uinput`, zero DOM/CDP scrapers, zero Python/GPU deps in the binary, zero `unsafe` in `skybleed`).

## Pure-Blood Wayland Stack

| Layer | Project | Role | Status |
|---|---|---|---|
| Protocol & compositor core | [**`bwl`**](https://github.com/ribelo/bwl) | Pure-Blood Wayland wire codec, 43 protocol bindings, multi-World compositor & client library | Public (`0.1.0`) |
| Headless agent WM | [**`argos`**](https://github.com/ribelo/argos) | Headless window-centric virtual Wayland WM ("tmux for Wayland desktops") + Agent-WM v1 MCP | Public (`0.0.2`) |
| Visual reflex executor | **`skybleed`** | God-mode MCP & CLI desktop reflex runner + embedded PsychoScript VM over `argos`, `niri`, and `pnyx` | Public (`0.2.0`) |
| Full desktop compositor | [**`pnyx`**](https://github.com/ribelo/pnyx) | Scrollable tiling Wayland compositor built on `bwl` with isolated Agent Worlds and concurrent seats | Public (`0.0.1-dev`) |

## Quickstart

### Install / Build

```sh
# Offline reproducible Nix package (produces ./result/bin/skybleed, 12.4 MB)
nix build --accept-flake-config .#skybleed

# Or inside devShell (Blood 0.0.24 + clang)
nix develop --accept-flake-config -c blood build --opt 3 skybleed.main -o skybleed
```

### 1-command or 1-paste MCP setup

Auto-register with Claude Code, Codex, OpenCode, Cursor, or Antigravity (atomic merge, never clobbers existing config; preview with `--dry-run`):

```sh
skybleed doctor --json
skybleed connect claude-code --backend niri --dry-run
skybleed connect claude-code --backend niri
```

Or paste directly into your MCP client config:

```json
{
  "mcpServers": {
    "skybleed": {
      "command": "skybleed",
      "args": ["mcp", "--backend", "niri"]
    }
  }
}
```

### CLI & Embedded PsychoScript

```sh
# Zero-API-key in-process TypeScript (desktop.* only)
skybleed eval --backend niri --code '
  const pts: Pt[] = [];
  for (let i = 0; i <= 32; i++) {
    const a = (i / 32) * Math.PI * 2;
    pts.push({ x: 640 + Math.cos(a) * 140, y: 400 + Math.sin(a) * 140 });
  }
  desktop.path(pts, { duration_ms: 800 });
  return pts.length;
'

# Run 100% locally against d1-2B (:8712), Ollama (:11434), or LM Studio (:1234)
skybleed run --backend niri --local auto --offline \
  "click 'Search'" "type wayland" "key Return"

# Hosted Liquid d1.3 / d1.3-ultra with opt-in secret & frame-region redaction
export LIQUID_API_KEY="liquid_..."
skybleed run --backend niri --redact --redact-rect 0,0,320,80 --journal run.jsonl \
  "click 'One way'" "click 'Where to?'" "type Zurich" "click blue 'Search' button"

# Autonomous pure-d1 goal loop (zero outer LLM)
skybleed do --backend niri --max-steps 18 \
  "Find one-way flights from Warsaw to Tokyo on January 15, 2027. Stop when flight results with prices are visible."
```

## How `skybleed` Compares

| Dimension | **`skybleed`** | OpenAI Skydive | `freefall` | `DeskDive` | Playwright | CUA |
|---|---|---|---|---|---|---|
| Runtime & footprint | Single 12.4 MB pure-Blood binary (`libc` + `libm`) | Cloud / desktop app | Electron / Node | Desktop agent app | Node + browser binary | Python + VM container |
| Internal LLM planner | None (calling MCP agent plans) | Built-in | Built-in | Built-in | None | Built-in |
| Desktop scope | Any Wayland app (`argos`, `niri`, `pnyx`; Hyprland/macOS/Windows backends in tree) | Full OS | Full OS | Full OS | Browser DOM only | Containerized OS |
| Wayland transport | Direct `bwl` wire + `SCM_RIGHTS` memfd | OS APIs | Subprocess / OS APIs | OS APIs | CDP | VNC / X11 |
| Headless multi-agent isolation | First-class (`argos` / `pnyx` Worlds, zero focus race) | Shared desktop | Shared desktop | Shared desktop | Per-browser context | Heavy per-VM |
| In-process script VM | Embedded pure-Blood PsychoScript (`desktop.*` + `d1.*`) | No | No | No | JS (DOM only) | No |
| Local / offline vision | `d1-2B` sidecar or Ollama/LM Studio (`--local auto --offline`) | Cloud only | BYO LLM | BYO LLM | N/A | BYO VLM |
| Atomic freshness guards | Compositor `damage_seq` + region hash + 8x8 BLAKE3 loop ring | Screenshot polling | Screenshot polling | Screenshot polling | DOM selectors | Screenshot polling |

## Why

- **Pure reflex runner + embedded TypeScript, zero internal LLM planner:** your calling agent (Codex, Claude Code, OpenCode, Mr. Robot) or your terminal is the planner. `skybleed` executes grounded visual step bursts (`run`), deterministic async waits (`wait` / `repeat`), continuous paced `Path` strokes, in-process TypeScript scripts (`eval` / `desktop_eval`, or pinned `script` steps inside `desktop_run`), and autonomous pure-`d1` goal loops (`do`) over `service Desktop`.
- **Pure-Blood `service Desktop` backends** (zero `grim`, zero `wtype`, zero `uinput`, zero `libwayland`, zero DOM/CDP scrapers):
  - **Live-verified on Linux `x86_64` Wayland:**
    - **`DesktopArgos` (`--backend argos`):** direct `agent.sock` + `SCM_RIGHTS` memfd, atomic `expect_seq` + `input_batch`, `damage_rects` + exact pixel-diff rebase for Chromium `wl_shm`.
    - **`DesktopNiri` (`--backend niri`):** direct `$NIRI_SOCKET` JSON IPC + pure-Blood Wayland client over `bwl` (`zwlr_screencopy_manager_v1`, `zwlr_virtual_pointer_manager_v1` v2, `zwp_virtual_keyboard_manager_v1`).
    - **`Desktop.Bleed` (`--backend pnyx`, also `bleed`):** connects to [`pnyx`](https://github.com/ribelo/pnyx) Agent World control sockets (`--pnyx-socket`, `PNYX_SOCKET`) over JSON-RPC + sealed `SCM_RIGHTS` memfd frames, atomic `input_batch` with region guard and ignore masks. With `concurrent_seats` on, an agent also acts on windows of the human World through input leases on its own seat. `skybleed mcp --target ID` confines a server to one window.
  - **Implemented in tree (unit/CI-tested, not yet released or live-verified on physical desktops):**
    - **`DesktopHyprland` (`--backend hyprland`):** Hyprland IPC + `bwl` Wayland client (`pkg/skybleed_linux/desktop_hyprland.blood`).
    - **`skybleed_macos` (`pkg/skybleed_macos`):** native macOS ARM64 backend package (CI-tested in `.github/workflows/macos.yml`).
    - **`skybleed_win` (`pkg/skybleed_win`):** native Windows `x86_64` backend package (CI-tested in `.github/workflows/windows.yml`).
  - **`DesktopReplay`:** deterministic fault-injecting test layer + cap-keyed conformance suite (`skybleed conformance`).
- **Pluggable vision (`Decider`) + `--offline`:** supports Liquid `d1` (`d1-2B` / `d1.3` / `d1.3-ultra`) and OpenAI-compatible vision endpoints (`--openai-url`, `--openai-model`, `--local auto`, `--offline` strict loopback latch). OpenAI-compat responses tag `calibrated: false` honestly instead of faking `d1` logprobs.
- **Lean MCP surface + opt-in `--redact`:** 5 MCP tools (`desktop_targets`, `desktop_look`, `desktop_run`, `desktop_eval`, `desktop_handoff`) plus static MCP resource `skybleed://types/skybleed.d.ts` (trimming ~5 KB from tool descriptions). Opt-in `--redact` scrubs secrets/tokens from JSONL journals and masks `--redact-rect` / `redact_rects` regions on frames before any hosted API upload.
- **Speed & anti-stupidity guards:** continuous `Path` strokes (16 ms Chrome-calibrated move pacing), multi-target single-call grounding bursts (up to 8 aimed targets / 32 steps), deterministic `NoEffect` on zero damage, and a 16-entry masked 8x8 BLAKE3 tile-hash loop ring.

## Empirical Benchmark (`docs/phase0-eval.md`)

Measured on **210 real 1280x800 `argos` Wayland frames** (`google-chrome-stable`, `electron`, native `gtk4`, `qt6 kcalc`, `foot`) + **300 absent-target negatives** + **100 before/after `noul` pairs**:

| Model | Concrete `box` hit | Median err | Goal-relative `box` hit | 2-img `noul` FPR | Warm latency (p50) |
|---|---:|---:|---:|---:|---:|
| **`d1.3-ultra`** (hosted, `do` default / escalation) | **99.5%** (209/210) | 2.0 px | **96.7%** (100% @ conf >= 0.85) | **0.0%** (0/50) | 400 ms (Warsaw, 8q PNG) |
| **`d1.3`** (hosted, `run`/`look`/`eval` default) | **99.5%** (209/210) | 2.0 px | 93.8% | **0.0%** (0/50) | 421 ms (Warsaw, 8q PNG) |
| **`d1-2B`** (optional local RTX 5070 Ti sidecar) | **99.5%** (209/210) | **0.9 px** | 74.3% (100% @ conf >= 0.50) | **0.0%** (0/50) | **92 ms** (1q) / **114 ms** (4q) |

Cascade gate (`d1-2B` local when `found >= 0.90 && confidence >= 0.80`, else escalate to `d1.3-ultra`): keeps **89.5%** of concrete calls local (~100 ms, $0) with **0 wrong boxes** and **0/300 absent false positives**, matching `d1.3-ultra` end-to-end accuracy (**99.5% concrete / 96.7% goal-relative**).

Live blind end-to-end runs verified on real 1080p60 sessions (zero DOM/CDP, zero hardcoded pixel coords):
- **Google Flights on live fullscreen `niri` (`skybleed do`):** Warsaw -> Tokyo Jan 15, 2027 to live prices in 21 `d1.3-ultra` calls ($0.0035, 32.9 s).
- **Grafana Play & TradingView (`skybleed do`):** folder navigation + time-range change (`15` calls, $0.0014) and cookie dismissal + 15m timeframe + Watchlist switch (`18` calls, $0.0015).
- **9x9 Minesweeper (`skybleed eval`):** grounded via `d1.ask()`, cell reading (`desktop.pixel()`) and constraint solver running 100% inside embedded pure-Blood PsychoScript — solved in 2 seconds (`3` calls, $0.00022).
- **2048 & Pokemon Showdown (`skybleed eval` + `d1.ask()`):** 168 continuous 2048 moves to `128` tile (score `1688`), 9-turn live Gen 9 Random Battle.
- **LibreOffice Calc & Excalidraw (`skybleed eval`):** live spreadsheet report formatting + bar chart (`6` decisions), 44/48-frame Color Scale pixel animations driven via cell formulas, and hand-inked `desktop.path` vector diagrams.

## Architecture

Strictly two narrow Blood `service` boundaries + embedded pure-Blood PsychoScript (`vendor/psychoscript`, `caps: []`, zero FFI):
- `Desktop` (`pkg/skybleed_core/desktop_types.blood`): Linux Wayland backends in `pkg/skybleed_linux` (`desktop_argos.blood`, `desktop_niri.blood`, `desktop_bleed.blood` for `pnyx` Worlds, `desktop_hyprland.blood`), native platform packages `pkg/skybleed_macos` and `pkg/skybleed_win`, and `DesktopReplay` (`desktop_replay.blood` + `desktop_conformance.blood`).
- `Decider` (`decider_types.blood`, `decider.blood`): lazy `Decider.Tiered` routing Liquid `d1-2B` / `d1.3` / `d1.3-ultra` and `Decider.OpenAICompat` (Ollama / llama.cpp / LM Studio / OpenRouter) with `--local auto` and `--offline`.
- `reflex.blood` (`reflex_types.blood`), `script.blood` (`script_types.blood`): step-burst executor, autonomous `do` loop, loop ring, freshness guards, and embedded PsychoScript VM.
- `redact.blood`, `doctor.blood`, `connect.blood`, `cli.blood`, `mcp.blood`: opt-in secret/frame redaction, live diagnostics, 1-command MCP installers, CLI, and stdio MCP server with `skybleed://types/skybleed.d.ts` resource.

## Development & Verification

```sh
nix develop --accept-flake-config -c blood check
nix develop --accept-flake-config -c blood lint skybleed
nix develop --accept-flake-config -c blood test
BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1 nix develop --accept-flake-config -c blood test
nix build --accept-flake-config --offline .#skybleed
```

## Known limitations

- **Live-verified / released target:** Linux `x86_64` Wayland (`argos`, `niri`, and `pnyx`). `DesktopHyprland`, `skybleed_macos` (ARM64), and `skybleed_win` (`x86_64`) are implemented in tree and covered by unit/CI checks, but are not yet live-verified on physical desktops or cut into binary releases.
- `DesktopNiri` and `DesktopHyprland` rely on `zwlr_screencopy_manager_v1`, `zwlr_virtual_pointer_manager_v1`, and `zwp_virtual_keyboard_manager_v1`.
- Optional local `d1-2B` Tier 0 sidecar (`sidecar/sidecar.py`) requires a CUDA GPU and PyTorch + `transformers`; OpenAI-compat local vision works with any vision model served by Ollama or LM Studio.

## Contributing

Pull requests are welcome. Because core execution sits strictly behind `service Desktop`, new platform backends do not need to touch `reflex.blood` or `script.blood`. Please keep `blood check`, `blood test`, memory-scrubbed tests, `blood lint skybleed`, and `skybleed conformance` passing for any new backend.

## License

MIT. See [LICENSE](LICENSE).
