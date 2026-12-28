# CLEO Android menu/runtime port for GTA: San Andreas

This branch targets **GTA: San Andreas Android 2.11.311 (`arm64-v8a`)** with SA:COOP's AML 1.5 runtime. It replaces the old embedded 32-bit ARM binary and ARM32-specific hooks with an AML-native 64-bit module. The work is on the existing `feature/arm64-gta-sa-classic-menu` branch of this repository.

## Menu behavior implemented

- `.csa` files are auto-start scripts; they are started after the game's initial three-second delay.
- `.csi` files are invokable scripts and appear in the CLEO menu; they are not auto-started.
- The menu opens with CLEO's top-centre downward swipe gesture.
- The menu has the classic blue translucent panel, title and close action, eight rows per page, left/right page navigation, and a page counter.
- Script names are normalized to readable lower-case labels (`gtasa.car_spawner.csi` becomes `car spawner`).
- `.fxt` files are parsed and can override the generated `CSI_n` labels.
- CLEO menu commands `0DF0`–`0DF6` are handled, including script-created menus (`0DF2`), delete (`0DF3`), touch result (`0DF4`), active item (`0DF5`/`0DF6`), and open-arrow control (`0DF0`/`0DF1`).
- Invokable-script commands `0DEE` and `0DEF`, touch-point/slide commands `0DE0`/`0DE1`, and the menu-button state commands `0DE2`/`0DE3` are implemented. The `AND_KeyboardEvent` hook maps Android key ID 8 to the CLEO menu-button state. PSP control commands `0DE4`/`0DE5` return false on Android.
- The legacy `00E1`/`80E1` touch-point test encoding is intercepted for CLEO scripts.
- Menu state and touch interactions have a host-side automated test in CI.

## Instant Mission Skip

- A built-in **`SKIP MISSION`** item is registered at the top of page 1 in the classic CLEO menu (`CSI_0`).
- Selecting `SKIP MISSION` queues a synchronous skip request on the game's script VM thread (`CTheScripts::Process` / `CRunningScript::Process`).
- Rather than killing the mission script thread, the mod scans the active mission's `MissionBlock` bytecode for its own legitimate `:MISSION_PASSED` handler (`0318` `SET_LATEST_MISSION_PASSED`, `0394` `PLAY_MISSION_PASSED_TUNE`, and `01E3`/`00BA` `M_PASS*`), unwinds the call stack to the top-level mission frame (`sp = 1`, preserving `stack[0]`), and redirects `currentIP` so GTA SA executes the mission's own rewards, storyline progression globals, and `:MISSION_CLEANUP`.
- Safety guards refuse to skip and display an on-screen status banner when no mission is active (`NO ACTIVE MISSION`), during an active cutscene (`WAIT FOR CUTSCENE`), after mission failure (`MISSION FAILED - RETRY FIRST`), during a top-level transition (`WAIT FOR MISSION TRANSITION`), or if a non-standard/side mission has no verifiable pass block (`SKIP UNAVAILABLE FOR MISSION`).

## Runtime coverage and limitations

This is a targeted menu/runtime port, **not a complete replacement for every CLEO Android opcode or plugin ABI**. The current implementation also contains the initial arithmetic handlers `0A8E`–`0A91`, script termination `0A93`, and compare flag `0AFF`. Most other CLEO opcode families, including `0DD0`–`0DDE`, are not implemented yet; an unsupported reserved opcode terminates its script rather than being passed into GTA's native opcode dispatcher.

The module has not been verified in a live game session on the target device. GitHub Actions proves the source compiles to an ELF64 AArch64 AML library and runs the isolated menu-state tests; it does **not** prove that every target symbol, in-game font call, script, or touch path behaves correctly on-device. Do not treat this as a final tested CLEO release until it has been installed and exercised in GTA SA / SA:COOP. The experimental train-freeze toggle has been removed.

## Build and install

GitHub Actions builds `libs/arm64-v8a/libCLEOMod.so` with Android NDK r24, C++17, and Android API 21+. Pushes to `feature/arm64-gta-sa-classic-menu` start the workflow. Install the generated library in the AML `mods` directory for the game.

Scripts and FXT files are scanned from `/sdcard/cleo/sa/`, `Android/data/<package>/cleo/`, and the `files/cleo/` / `files/cleo/sa/` fallbacks beneath the game's Android data directory.

## Target verification

The intended target is GTA SA 2.11.311 with `libGame.so` GNU Build ID `84a3af6e60203efe45dc9f06b77ce5ca9e9dacc9`. The module refuses to install hooks if a different or unidentified game binary is loaded.
