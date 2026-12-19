# GhostFix · LAN disconnect cleanup (Global)

> [中文](README.md) | English

When the host kicks a disconnected player in a Gathering Storm LAN match, the session may wait indefinitely for confirmation. This host-side example invokes the native departure path and works with the [GameCore plugin](../../GameCore/GhostFix_GameCore/README.en.md) to correct the affected connection message. It does not select or kick players on its own. Clients need no GhostFix plugins.

## Build and use

Run from the repository root in a VS 2022 Developer PowerShell with v143 (including MASM), the Windows SDK and C++20. Both projects use the repository's HookAPI header directly.

```powershell
msbuild recipes/Global/GhostFix/dll/GhostFix.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild recipes/GameCore/GhostFix_GameCore/dll/GhostFix_GameCore.vcxproj /p:Configuration=Release /p:Platform=x64
```

Follow the [plugin guide](../../../docs/PLUGIN_GUIDE.en.md) to prepare an isolated Loader-enabled test mod. Copy both outputs from `x64/Release/` to these paths under that mod.

| Path | Role |
|---|---|
| `Binaries/Win64/Plugins/Global/CCBGhostFix.dll` | EXE session, native PlayerLeft, AI takeover |
| `Binaries/Win64/Plugins/GameCore/CCBGhostFixCore.dll` | Current player lookup and PlayerConnectionChange (PCC) |

Keep both filenames for Loader deduplication. Do not rename the plugins to run multiple copies or mix builds. Enable only one provider and verify the selected paths in the Loader log. Game files, the Loader and a standalone mod are outside this example.

## Lifecycle

Global registers five EXE observers through Loader InstallHook. The [Win64 shims](dll/entry.asm) preserve integer, vector and stack arguments and forward to Loader's originals. They pass through until the local XP2 companion completes a synchronous Ready / Challenge / Accepted exchange. Each match has a fresh epoch. No game object pointers cross the message bus.

The [repair](dll/ghostfix_core.cpp) records kick events and asks Core to confirm the player. It uses the captured session or the network manager first. Only a pending kick with no session can trigger a background search for the matching object. During forced departure, three interior PlayerLeft branches use Patch / Unpatch. Each edit is checked immediately before use and restored in reverse order. An incomplete override aborts the repair. A refused restore stops further repairs and requires a restart. These temporary changes are process-wide, so concurrent departures need live testing.

On End, Global disables observers, signals workers and clears match state after draining them. Loader owns the process-wide EXE hooks and the per-match PCC hook. Up to eight kick marks remain valid for five minutes within a match to cover delayed PCC messages. Check reconnects to the same slot within that window.

## Compatibility and checks

Windows x64, DX11 or DX12, Gathering Storm. The ten [EXE bindings](dll/ghostfix_exe_layout.h) use HookInfoExe and HookRva keys from rva_to_symbol. Loader resolves the running addresses via SymbolMatch. Core requests PCC by name. No build ID or file digest is required.

The constructor supplies the session vtable. Two independent references must agree on the network manager. [Image bounds and page checks](common/ghostfix_target.h), vtable slots, slot accessors, instruction checks and PCC field reads guard the known layouts. Missing symbols, conflicting hooks or incompatible layouts can disable the repair. After an update, follow the [binding rules](../../../AGENTS.md) and recheck the relevant function bodies if activation fails.

1. Enter a LAN match as host. Check for `CCBGhostFix: activated` and `hooks=5`. Global ready alone is insufficient.
2. Check an ordinary reconnect, then kick a disconnected client. Verify slot cleanup, AI takeover, turn progression and save reload. Check a simultaneous departure and a reconnect to the same slot.
3. Return to the menu. The stopped log should show zero patches, threads and callbacks. Start another match and check the fresh epoch and absence of old kick marks. Enable Loader debug logging for detailed observations.
