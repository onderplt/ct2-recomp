# CT2-Recomp (Super Striker 2 Native Port — PC & Android)

A clean-room, open-source **6502 + MMC3 static recompiler and native runtime** for **PC (Windows/Linux/macOS)** and **Android (ARM64/NDK)**, designed for *Captain Tsubasa Vol. II: Super Striker* (NES, Mapper 4 / MMC3).

> **Legal Notice:** This repository contains **zero** copyrighted ROMs, graphics, audio, text, or game assets. Users must supply their own legally obtained Japanese `.nes` ROM and optional `.ips` / `.bps` translation patches (e.g., Turkish or English).

## Features
- **Clean-room 6502 → C Static Recompiler (`tools/recomp6502.py`):** Translates all 32 PRG-ROM 8 KB banks of a user-supplied MMC3 `.nes` ROM (with optional `.ips`/`.bps` patch pre-applied) into native C11 code.
- **Built-in IPS & BPS Patcher (`src/core/patcher.c`):** Apply Turkish/English `.ips` or `.bps` language patches directly in memory at runtime on both PC and Android without modifying the original `.nes` file.
- **Shared C11 Runtime (`src/core/`):**
  - MMC3 (Mapper 4) bank switching + scanline IRQ counter (for split-screen match HUD and cutscene animations)
  - 2C02 PPU renderer (256×240 RGBA8888 framebuffer, 8×8/8×16 sprites, scrolling, sprite-0 hit)
  - 2A03 APU synthesizer (Pulse 1/2, Triangle, Noise, DMC @ 44.1 kHz PCM)
  - Hybrid static-recomp + 6502 fallback execution (automatically handles runtime-patched PRG banks)
  - Save State slots (`F5`/`F7` on PC, quick buttons on Android)
- **PC Target (`src/platform/pc/`):** Native Win32 (zero external DLLs required on Windows!) and optional SDL2 backend for Linux/macOS/Windows.
- **Android Target (`android/`):** Native NDK + Kotlin/SAF ROM & `.ips`/`.bps` patch picker, **HID Gamepad support (GameSir G8, Xbox, DualSense, etc.)**, and touch overlay.

## Quick Start (PC)

### Option 1: Build with Runtime ROM + Optional Patch (No ROM needed at compile time)
```bash
cmake -B build
cmake --build build --config Release
./build/ct2_recomp --rom path/to/ct2_jp.nes --patch path/to/turkish.ips
```

### Option 2: Full Static Recompilation (6502 → C → Native Binary)
```bash
python tools/recomp6502.py --rom path/to/ct2_jp.nes --patch path/to/turkish.ips --out generated
cmake -B build -DCT2_USE_STATIC_RECOMP=ON
cmake --build build --config Release
./build/ct2_recomp --rom path/to/ct2_jp.nes --patch path/to/turkish.ips
```

## Controls (PC)
- **D-Pad:** Arrow Keys or WASD
- **A Button:** Z / J
- **B Button:** X / K
- **Start:** Enter / Space
- **Select:** Right Shift / Tab
- **Save Slots (1–5):** `F2` cycle slot, `F5` Save, `F7` Load *(plus automatic Auto-Save on exit & every 60s!)*
- **Animation / Game Speed:** `F3` (or Gamepad `LB`) cycles `1x / 1.5x / 2x / 3x`; hold `LShift` / `F1` / `RB` for instant 3x boost
- **Change ROM / Patch:** `Ctrl+O` *(saved once in `ct2_config.ini`, never asks again on next launch)*
- **Reset:** `Ctrl+R`
- **Gamepad:** XInput controllers supported automatically

## Android Build & Controls
Open `android/` in Android Studio (or download the APK from GitHub Actions).
- Select your `.nes` ROM (+ optional `.ips`/`.bps` patch) **once** — it is cached inside the app and launches automatically next time, resuming your **Auto-Save**.
- Supports **GameSir G8 / HID Gamepads** (`L1` cycles `1x/1.5x/2x/3x` speed, `R1` hold 3x boost) and a toggleable **Touch** overlay, plus **5 Save Slots**.
