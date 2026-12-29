# skybleed

Blood-native god-mode MCP & CLI desktop reflex runner powered by Liquid AI decision models (`d1-2B` local Tier 0 sidecar / `d1.3` / `d1.3-ultra`).

Stack: `bwl` (pure-Blood Wayland protocol/compositor) -> `argos` (headless virtual Wayland WM per agent) -> `skybleed` (fast verified visual reflex executor). (`bleed` is reserved for the future `niri`-replacing scrollable compositor.)

## Dev environment & verification

```sh
nix develop --accept-flake-config -c blood check
nix develop --accept-flake-config -c blood test
nix develop --accept-flake-config -c blood lint
```

Run memory-scrubbed tests before finishing a milestone:

```sh
BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1 nix develop --accept-flake-config -c blood test
```

## Architecture & invariants

### 1. God-mode pure MCP reflex runner (zero internal LLM planner, zero safety theater)
- `skybleed` NEVER contains an internal LLM planner or LLM provider harness. The external calling agent (Codex, Claude Code, OpenCode, Mr. Robot, etc.) IS the planner.
- `skybleed` is **god-mode and fast by default** (like `argos`): optimize for speed, accuracy, and capability — NO `RiskTier`/`Commit` stops, NO `gate_id` authorization ceremony, NO `HandoffTrigger` login/payment/2FA classifiers, NO seat-idle nanny waits, and NO `ext-idle-notify`/`evdev` human-policing machinery.
- Keep strictly two narrow Blood `service` boundaries:
  - `Decider`: typed decision-model interface (`noul`, `choice`, `score`, `box`, `boxes`, `text`, `number`, `date`) matching the Liquid `d1` schema. Local `LiquidAI/d1-2B` runs as a tiny external loopback HTTP sidecar (PyTorch+`transformers` CUDA), keeping the Blood binary 100% pure Blood with zero GPU/Python deps, with optional hosted `d1.3` / `d1.3-ultra` escalation behind `Decider`.
  - `Desktop`: minimal capability-explicit desktop surface abstraction (`Desktop.Argos`, `Desktop.Bleed`, `Desktop.Niri`, `Desktop.Hyprland`, `Desktop.Broker` in `pkg/skybleed_linux`; `Desktop.Win` in `pkg/skybleed_win`; `Desktop.MacOS` in `pkg/skybleed_macos`; `Desktop.Replay` for deterministic fault-injection). Core executor code (`pkg/skybleed_core`) never names an OS backend directly and has zero `bwl` or FFI dependencies.
- Never build heavy OS/DOM workarounds (no AT-SPI2/D-Bus, no custom CDP DOM scrapers).

### 2. Fast reflex execution, embedded PsychoScript & plan caching
- Expose `desktop_targets`, `desktop_look`, `desktop_run` (step bursts, lookahead grounding, continuous `Path` strokes, pinned Mode A2 `script` steps, optional `expect` verify), `desktop_eval` (Mode A1 embedded pure-Blood PsychoScript with `desktop.*` + `d1.*`), and explicit opt-in `desktop_handoff` over MCP (`pkg/mcp` stdio) and CLI (`targets`, `look`, `run`, `do`, `eval`, `types`, `handoff`, `conformance`, `journal`, `mcp`).
- **Zero-`d1` lazy `Decider` invariant:** `desktop.*`-only scripts and direct coordinate/key/path commands MUST work with unset `LIQUID_API_KEY`, no local sidecar, and zero model calls; `Decider` is only invoked when `d1.*` or visual grounding is actually requested.
- Every run appends a structured JSONL journal (`ScriptStarted`/`ScriptEnded` included) that doubles as offline calibration, eval fixtures, replayable cached plans, and input to the optional separate `pkg/ui` inspector.

### 3. Speed & anti-stupidity guards (never safety bureaucracy)
- Freshness (`InputGuard.Region`) uses `argos` `expect_seq` / `damage_rects` + exact pixel-diff fallback (and region hash checks on `niri`) purely for **speed and accuracy** (avoiding mis-clicks on shifting frames and reusing lookahead boxes across multi-field bursts).
- Zero damage within the quiet window is deterministically `NoEffect` (skips wasted post-action model calls).
- Loop detector ring over `(pre_tile_hash, step_id, quantised_box, post_tile_hash)` using masked 8x8 BLAKE3 tile hashes so it never clicks a dead pixel forever.
- Simple anti-stupidity stop conditions ONLY (`Done`, `TargetNotFound`, `LowConfidence`, `NoEffect`, `LoopDetected`, `StaleExhausted`, `BudgetExhausted`, `TargetLost`, `Locked`) returning clean handback state (`completed`, `stopped_at`, `reason`, `last_frame`) to the calling MCP agent.
- Calibrate confidence thresholds empirically from real 1280x800 traces, never guesswork.

### 4. Hard NO list
Do not add: internal LLM planners or LLM provider zoos, safety theater (`RiskTier`/`Commit` stops, `gate_id`, login/2FA/payment classifiers, seat-idle nanny waits, `ext-idle-notify`/`evdev` policing), `uinput`/`libei`/portal/X11 mouse hijack or `grim`/`wtype`/`hyprctl` subprocess wrappers, voice/TTS/audio, Electron/tray/orb overlays (opt-in `--annotate` Reflex Sight uses thin native click-through OS overlays only, keeping zero GUI toolkit deps), WebRTC/video streaming, in-binary local inference/GPU deps, AT-SPI2/D-Bus, custom CDP DOM scrapers, RAG/vector memory/YAML workflow DSLs, or regex over model prose. Native OS backends (`pkg/skybleed_win`, `pkg/skybleed_macos`) live in cleanly separated workspace packages with thin C/Obj-C FFI shims while `pkg/skybleed_core` stays 100% pure Blood with zero `unsafe` and zero `bwl` dependency.

## Engineering workflow

- **Contract-first development:** Vlad or `openai/gpt-6.3-astra` (`high` effort) authors all public Blood structs, enums, and `service` contracts before delegating implementation and tests to Subagents.
- **Explicit visibility, zero `unsafe`, zero shims:** Keep `pub`/`priv` explicit, zero `unsafe` in `skybleed`, and zero backward-compatibility shims or dead code.
- **Empirical discipline:** Every threshold and grounding change must be backed by real 1280x800 frame traces, never guesswork.
