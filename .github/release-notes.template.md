# NoExcuse-SR __TAG__ — RDNA 2 Stability Fixes & Intel Arc (Phase 1) Support

> [!NOTE]
> **Zero Recompile Upgrade (AMD):** On RDNA 2 & RDNA 3, existing `v2.2.0+` unified **528-shader** caches are reused immediately with no recompilation wait. On **Intel Arc**, run the transpiler once to build Auto SIMD16/32 (`FLAG_WAVE_AUTO`) shaders. On **RDNA 4 (`RX 9000`)**, NoExcuse-SR is **not recommended** — use native AMD Adrenalin FSR 4 with **NoExcuse-FG** only.

## What's New in __TAG__

- **Intel Arc Phase 1 Support (Alchemist / Battlemage / Core Ultra Arc iGPU):**
  - Added capability-gated DX12 native **DP4A + FP16 (Auto SIMD16/32)** shader compilation (`FLAG_WAVE_AUTO`) with zero Vulkan bridge overhead and zero explicit `[WaveSize(64)]` restrictions.
  - Added an isolated `fsr412_core.dll`-only PE IAT compatibility shim (`D3DKMTQueryAdapterInfo` + thin DXGI adapter proxy) so games, OptiScaler, and NoExcuse-FG stay 100% untouched.
- **Multi-GPU (iGPU + dGPU) Adapter Selection Fix:** `fsr412_transpiler.exe` now skips software adapters and selects the highest-VRAM discrete AMD or Intel Arc GPU instead of stopping at the first adapter (fixing Ryzen iGPU + RX 6000/7000 or hybrid Intel+AMD systems).
- **OptiScaler / Spoofed `family >= 0x98` Protection:** Hardened `apu_compat.h` so spoofed RDNA 4 family IDs on known RDNA 2 (`0x73A0..0x743F` & RDNA 2 APUs) or RDNA 3 (`0x7440..0x74DF`) hardware are restored to Navi 2x / Navi 3x instead of crashing in the FP8 provider. Genuine RDNA 4 and unknown future PCI IDs remain untouched.
- **Global `fsr412_core.dll` Priority:** Prioritized the verified global `%LOCALAPPDATA%\FSR412_RDNA3_Opt\fsr412_core.dll` (`4.1.2.4555`) ahead of local `>= 40 MB` `.dll.old` backups so older game-bundled FSR 4.0.x/4.1.1 DLLs cannot cause shader hash mismatches.
- **Safer `OVERRIDE_VERSION` Stripping & Version Banner Sync:** `ffxCreateContext` now safely unlinks `FFX_API_DESC_TYPE_OVERRIDE_VERSION` nodes even when unknown extension nodes exist in the chain (and restores the caller's pointers immediately after the call). Synced log/OptiScaler plugin banners to a single `v2.2.7` constant.

## Included Core Features
- **3 Live Super Resolution Modes (RDNA 3, RDNA 2 & Intel Arc):** Instant `[Home]` switching between **`FSR4+`**, **`FSR4-`**, and **`FSR4- Lite`** with live pre-HUD **RCAS Sharpness** and zero game restarts.
- **Unified Menu & OptiScaler v10+ Plugin:** Integrates directly into NoExcuse-FG's `[Home]` overlay and OptiScaler's `PLUGINS → NoExcuse-SR` tab.

---

> [!CAUTION]
> **Single-Player Games Only:** Do not use NoExcuse-SR in online or multiplayer games protected by Anti-Cheat (EAC, BattlEye, Ricochet, Vanguard, VAC, etc.).

> [!IMPORTANT]
> **Zero Proprietary AMD Blobs:** This release archive contains only local build/install tools and the proxy DLL; shaders are generated locally on your PC from your own official AMD FSR 4.1.2 DLL.
