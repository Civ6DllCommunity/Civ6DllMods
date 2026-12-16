# PolicyObsolescenceTiming

> [中文](README.md) | English

> Category: **NewFeature / GameRule** · Back to the [project overview](../../../../README.en.md)

Policy obsolescence timing. When a civic completed at turn start makes a slotted policy card obsolete, vanilla removes the card
**before** cities and units are processed; this module moves the removal to **after** this turn's city, unit and other processing,
so the card still applies to this turn's processing and the slot is already empty when the player starts acting.
A game setting (off by default) additionally removes obsolete cards at once when a civic is completed mid-turn.

It **changes game results**, so it is not a BugFix; it lives in a new NewFeature folder, `GameRule/` (modules that change a game rule or processing order).

**Credit**: this feature (postponed removal at turn start, optional immediate removal mid-turn) was first implemented by the Workshop mod [PolicyObsolescenceTweaks](https://steamcommunity.com/sharedfiles/filedetails/?id=3673097433) (c6se). This module's hook sites follow it. The code was written independently from the game's own machine code and contains none of its code or binaries. c6se mods and Civ6DllLoader cannot be active together; this module is the version for Civ6DllLoader users.

## Behaviour

| | When | Switch |
| --- | --- | --- |
| **Default** | During turn activation: the `ObsoletePolicies` call at the end of `DoCulture` (which removes every obsolete card) is postponed until after this turn's religion, great-person points, influence, diplomacy, cities, congress, espionage, resources, units, governors, trade, eras and per-city processing, right before the `[gameSignals+0x9d8]` signal is dispatched | None; always on once the module is installed (like the other result-changing modules of this project) |
| **Optional** | A civic completed outside turn activation (Inspiration, Great Person, script): `ObsoletePolicies` is called at once. Vanilla never removes obsolete cards on these paths and waits for the next turn activation; with this module and the option off, they wait until after the next turn activation's city and unit processing | Game setup → Advanced Options → "Remove Obsolete Policies Immediately", **off by default** |

Unchanged: research (`DoResearch`) and gold (`DoTaxForGold`) are processed before `DoCulture`, so they already used the old card in vanilla;
culture itself is banked inside `DoCulture`. `GrantRandomCivics` already calls `ObsoletePolicies` itself in vanilla; the module leaves it alone.

## Vanilla order

`GameCore::Player::TurnManager::DoTurnActivate` (0x3442f0):

```
DoResearch, DoTaxForGold, Deal::Manager::DoTurn
Culture::DoCulture            (0x3443a3)  culture banked, civics completed; calls ObsoletePolicies at 0x27dd20
Religion, GreatPeoplePoints, Influence, Diplomacy, Cities::DoTurnActivate, Congress, Espionage,
Resources, Units::DoTurnActivate, Governors, Trade, Stats, Eras, per-city City::TurnManager::DoTurnActivate,
resource maintenance, unit movement restore ...
Dispatch [gameSignals+0x9d8]  (0x34482a)  <- the postponed ObsoletePolicies runs right before this
Dispatch [gameSignals+0x9c0]  (0x344850)
UpdateInfluenceMap, AI
```

## How

Five function-entry hooks, no byte patches inside function bodies:

| Hook | Role |
| --- | --- |
| `DoTurnActivate` | Marks "inside turn activation" (per thread, nestable); runs a still-pending call after it returns (fallback timing) |
| `DoCulture` | Marks "inside DoCulture" |
| `ObsoletePolicies` | A call made by `DoCulture` during turn activation: remember the Culture object, do not run; every other call runs as usual |
| `ProtoSignal<void(const T*)>::Dispatch` | When the signal is `+0x9d8` of the signal block at `[ms_pkCurrentGame]+0x280`, run the pending call first (exact timing) |
| `SetCulturalProgress` | Optional feature: if it returns "civic completed", the option is on and we are not inside turn activation, call `ObsoletePolicies` at once |

A postponed call is never dropped: if a second Culture is postponed in the same activation the first one runs first; if the signal is never
seen it runs after `DoTurnActivate` returns; calls on any other thread take the vanilla path.

## Targets and safety checks

Build: `GameCore_XP2_FinalRelease.dll`, Steam 1.0.12.74 (build 1331792), sha256 `4de40abf…3fbd4dc8`.

| Target | RVA | Decorated name (to be checked with `rva_to_symbol`) | Entry bytes checked |
| --- | --- | --- | --- |
| `Player::TurnManager::DoTurnActivate` | `0x3442f0` | `?DoTurnActivate@TurnManager@Player@GameCore@@QEAAX_N@Z` | 14 |
| `Player::Culture::DoCulture` | `0x27da90` | `?DoCulture@Culture@Player@GameCore@@QEAAXXZ` | 14 |
| `Player::Culture::ObsoletePolicies` | `0x2829c0` | `?ObsoletePolicies@Culture@Player@GameCore@@QEAAXXZ` | 15 |
| `Player::Culture::SetCulturalProgress` | `0x284bb0` | `?SetCulturalProgress@Culture@Player@GameCore@@QEAA_NW4CivicTypes@3@V?$FixedPointT@$07@@@Z` | 14 |
| `ProtoSignal<void(const T*)>::Dispatch` (identical instances folded by the linker; the symbol database names the `Unit::Instance` one) | `0x227580` | `?Dispatch@?$ProtoSignal@$$A6AXPEBVInstance@Unit@GameCore@@@ZU?$CollectorDefault@X@SignalBase@Message@3@@SignalBase@Message@GameCore@@QEAAXPEBVInstance@Unit@4@@Z` | 16 |
| Data `Context::Globals::ms_pkCurrentGame` | `0xb8aa68` | — | confirmed from the `mov rax, [rip+disp32]` at `DoTurnActivate+0x521` |

| Layer | What | On failure |
| --- | --- | --- |
| Address | First `ResolveByRvaEx(kHookImageGameCoreXP2, rva, kSectionImage)` (raw RVA of this build, uncorrected); if the bytes differ, `HookRva(rva)` (loader remapping via its symbol database) | — |
| Entry bytes | The address from either path must start with the bytes in the table | That target is not hooked; logged |
| Deferral set | `DoTurnActivate`, `DoCulture`, `ObsoletePolicies` are all verified before any hook; installed "runner first, deferrer last", so if an `InstallHook` fails the hooks already in place do nothing | Module inactive; vanilla timing |
| Exact timing | All three matched at their **raw** RVAs, the operand at `DoTurnActivate+0x521` is exactly `ms_pkCurrentGame`, and `Dispatch` matches at its raw RVA | Fallback timing: after `DoTurnActivate` returns (still after this turn's city and unit processing, only after the turn-start signal) |
| Optional feature | `SetCulturalProgress` verified and the loader has the needed Lua entries | Option unavailable; `SetImmediate` returns false; deferral unaffected |

**Why entry bytes are checked (unlike the default in [Compatible address resolution](../../../../README.en.md)):** every target is hooked at its entry and the
loader accepts only one hook per address, so the module could not be installed on an entry someone else already rewrote anyway. A failed check only turns off this
module (or its optional part), never other modules, and the log names the target. The decorated names come from the community IDA database of this build and have
not been checked with `rva_to_symbol`; a reviewer can run:

```bash
tools\rva_to_symbol.exe -gamecore {0x3442f0,0x27da90,0x2829c0,0x284bb0,0x227580}
```

The `Dispatch` hook sees every dispatch of signals of that shape; the detour's first test is "is a call pending", and with none it forwards straight to the original.

## Game setting and Lua

| File | Content |
| --- | --- |
| `Civ6Mod/Data/GameSetup.sql` | One `Parameters` row: `POLICY_OBSOLESCENCE_TIMING_IMMEDIATE`, bool, Advanced Options, default 0; hidden in World Builder |
| `Civ6Mod/Text/GameSetup_Text.xml` | Option name and description (English, Simplified Chinese), loaded in the front end and in game |
| `Civ6Mod/Script/GameSetupBridge.lua` | Gameplay script: on entering a game / loading a save, reads `GameConfiguration` and calls `PolicyObsolescenceTiming.SetImmediate(on)` |

Lua interface (gameplay context only; present only when the deferral part is active):

```lua
PolicyObsolescenceTiming.SetImmediate(true)   -- true = option available and set; false = SetCulturalProgress not hooked, option has no effect
```

A mod that ships only the plugin DLL without these three files gets the default behaviour; the optional feature stays off.

## Multiplayer and saves

It changes when synchronized state is processed, so every player must run the same plugin version. Nothing is written to saves; loading a save works as usual.
Do not enable it together with another DLL mod that changes policy obsolescence by hooking the same entries (the loader refuses the second hook; whichever loads later is inactive).

## Log

```
[PolicyObsolescenceTiming] active: obsolete policy cards are removed after turn processing (timing=before post-units signal); immediate removal on mid-turn civic completion: available (game setup option, default off)
[PolicyObsolescenceTiming] immediate removal on mid-turn civic completion = 0
```

The second line is written whenever `GameSetupBridge.lua` calls `SetImmediate` (entering a game / loading a save). `Lua.log` has a matching line
`PolicyObsolescenceTiming|plugin=present|immediate=false|available=true`.
When inactive you see `entry bytes do not match ...`, `InstallHook failed ...` or `NOT active ...`;
`timing=after DoTurnActivate (fallback)` means the exact timing could not be confirmed and the fallback timing is used.

## Tests

Off-game state-machine test (fake loader and fake game functions placed at the real RVAs of a 12 MB fake image; hooks swap call-table slots):
deferral and run order during turn activation, `activate=false`, calls outside the turn, optional feature on / off / progress without completion,
refusal on entry-byte mismatch, loader remapping and fallback timing, global not confirmed, `Dispatch` or `SetCulturalProgress` bytes differ,
loader without Lua entries, non-Gathering-Storm ruleset, hook refused, nested activation, two Culture objects, other threads, `Shutdown`: 35 of 35 pass.

## Origin

Ported from the author's earlier standalone Civ6DllLoader plugin (written independently from the game's own code, loaded in real games and in use by players).
Only the interface layer changed: log prefix, the Lua interface became a global table, the game-setting files moved into this project's `Civ6Mod/`; the state machine is copied line by line.
