# CLEO 64-bit for GTA: San Andreas Android

A clean-room AML module targeting **GTA: San Andreas Android 2.11.311 (`arm64-v8a`)**, including SA:COOP's AML 1.5 runtime. This branch does not load Alexander Blade's old 32-bit `libcleo.so` and does not use the old ARM32 CLEO binary offsets or Thumb trampoline.

## Build

GitHub Actions builds `libs/arm64-v8a/libCLEOMod.so` with Android NDK r24, C++17 and Android API 21+. Pushes to `feature/arm64-gta-sa-classic-menu` start the build. Download the `CLEOMod-arm64-v8a` artifact and install the library in the AML `mods` directory.

## Current runtime foundation

- AML-native module bootstrap and symbol-based hooks against `libGame.so` (with `libGTASA.so` fallback).
- Native 64-bit `CRunningScript` layout assertions for the 2.11.311 build.
- `.csa` auto-start and `.csi` menu-invoked script discovery from `/sdcard/cleo/sa/`, `Android/data/<package>/cleo/`, and `Android/data/<package>/files/cleo/` / `files/cleo/sa/` fallbacks.
- Swipe-down classic-style script menu rendered through the game's HUD/font functions.
- Initial native handlers for `0A8E`-`0A91` arithmetic, `0A93` script termination and `0AFF` compare flag. Ordinary game SCM opcodes are delegated to the game's own VM.
- Optional train freeze toggle for train vehicle subclass 6.

## Compatibility status

This is the first clean-room 64-bit runtime build, **not a full drop-in implementation of every legacy CLEO opcode**. Unsupported CLEO-reserved opcodes in `0A8E`-`0AFF` and `0DD0`-`0DDF` terminate the affected script with a warning rather than entering the game's unknown opcode dispatch. File-format edge cases, broad opcode coverage, custom GXT label registration and on-device mission testing remain to be completed. Test on a backed-up game install and only use scripts from trusted sources.

## Target verification

The intended SA:COOP target is GTA SA 2.11.311 with `libGame.so` GNU Build ID `84a3af6e60203efe45dc9f06b77ce5ca9e9dacc9`. The runtime requires the corresponding exported script VM, HUD and touch symbols.
