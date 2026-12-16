# SyncArchiveIndex

> English | [中文](README.md)

> Category: **NewFeature / Performance** · Back to [Project overview](../../../../README.md)

With many modifiers, one registration table slows down save loading, turn processing and quitting to the main menu. This module makes lookups in that table stop comparing entry by entry; the table itself is not changed by a single byte.

## Problem

The game creates a sync archive object (`FAutoArchive`) for every unit, city and player, and for **every modifier**.
On creation its 64-bit id is registered with the executable's `FGameSyncManager`, on destruction it is unregistered.
The table is the `eastl::hash_map<uint64_t, FAutoArchive*>` at `FGameSyncManager+0x10`; bucket = **low 32 bits** of the id % bucket count.

GameCore builds modifier ids with the instance number in the **high 32 bits** and constant low 32 bits (player = -1, type = 0x45),
so every modifier lands in **one bucket**, a chain tens of thousands long:

| Operation | Vanilla | With chain length N |
| --- | --- | --- |
| register a new id (`Register`) | two inlined finds + the duplicate check in `DoInsertKey`: 3 walks of the chain | O(N) |
| unregister (`Unregister`) | find + predecessor search in `erase`: 2 walks | O(N) |
| one save load / one turn | thousands of registrations and removals | **O(N²)** |

Late in a large modded game this costs tens of seconds per save load and noticeably slows turn processing and quitting to the main menu.

## Approach

Hook `FGameSyncManager::Register` (vtable slot 0) and `Unregister` (slot 1) and keep a side index
`key → {node, predecessor}`, so the duplicate check and the predecessor search no longer walk the chain.

- **The table itself is not changed**: same bucket function, same nodes, same chain order; `GetRehashRequired` → `operator new[]` →
  `DoRehash` and `deallocate` are called in the same order with the same arguments, and rehashes happen at the same moments.
  Everything that iterates the table (multiplayer sync checks, snapshots) sees exactly what vanilla builds.
- **Paths where vanilla only writes a log line** (no id, id collision, unregistering an unknown object) and anything unexpected go to the original function.
- The instruction-level correspondence with the disassembly is documented in `SyncArchiveIndex_Core.h`.

## Addressing and safety checks

| Layer | What | On failure |
| --- | --- | --- |
| Addresses | one RVA table per executable (DX11 / DX12, `SyncArchiveIndex_Targets.h`); `GetImageInfo` base + RVA, no SymbolMatch correction | — |
| Byte checks | FNV-1a 64 hashes of 11 ranges: `Register`, `Unregister`, `Erase`, `DoInsertKey`, `operator[]`, `DoRehash`, `GetRehashRequired` and its prime table, the allocate / free entry points, the constructor that fixes the table layout; vtable slots 0/1 must point at `Register` / `Unregister` | nothing is hooked; the log names the range and whether its entry is already a `jmp` from another plugin |
| Hooking | `InstallHook` refused (address held by another plugin) | not active; an installed detour passes every call to the original |
| Before every operation | index fingerprint (bucket array pointer / bucket count / element count) vs the table; head-of-bucket check for unseen inserts | index rebuilt from the table |
| Table itself inconsistent | rebuild finds a duplicate key, a node in the wrong bucket, or a node count that differs from the element count | fast path off for the session; every call goes to the original |
| Audit | full table-vs-index comparison at the start of every burst of operations | fast path off |
| Out of memory | the index's own allocation throws | fast path off (the table is consistent at that point, see the source comments) |

Why raw RVAs rather than `HookName` / `ResolveByRva`: what is checked is whole function bodies and offsets inside them, which only hold for this one build;
the byte check is itself the "is this the right function" test. After a game update the hashes differ, the module stays off and the game runs as vanilla.
Function names can be looked up with `tools/rva_to_symbol` ([PLUGIN_GUIDE §5.8](../../../../../../../docs/PLUGIN_GUIDE.md)), e.g.
`tools\rva_to_symbol.exe -dx12 0x7f77c0`.

The entry hashes include the prologues, so if another plugin hooked `Register` / `Unregister` first, this module sees a mismatch and stays off
(the case PLUGIN_GUIDE §5.9 describes): only this module falls back to vanilla, the other modules are unaffected.

Diagnostic parameters (`sf::Config`, no runtime switch): `Verify=0` (cross-check the first N operations with a vanilla walk), `Audit=1`, `BurstGapMs=2000`.

## Measured effect

Measured with the original plugin (same code) on a large modded save:

| Case | Vanilla | With the fix |
| --- | --- | --- |
| loading a save | 143 s | **79 s** (deserialization stage 69.3 s → 13.2 s) |
| one late-game turn (great-work search already skipped; this module together with [CityPlotScan](../../../../../../GameCore/Civ6BasePlugin_GameCore/dll/NewFeature/Performance/CityPlotScan/README.en.md)) | 57.8 s | **33.5 s** |

In verify mode about 74,000 in-game registrations / removals were cross-checked, 0 mismatches. The original repository's offline tests
(re-run against the ported code) feed one random operation stream to a vanilla model and to this module and compare, after every step,
the return value, the sequence of helper calls and the whole table (including a 120,000-entry table with 16 rehashes): all identical.

## Source

Ported from `Civ6Perf_SyncFix` of [civ6-performance](https://github.com/bingyang1132/civ6-performance) (MIT),
an independent implementation written against the game's machine code. Only the interface layer changed: no ini (the diagnostic
parameters take the original release defaults), no separate log file, no session summary at unload; hooking, checks, index
maintenance and fallback logic are carried over line by line.

## Log

```
[SyncArchiveIndex] active on CivilizationVI_DX12.exe: FGameSyncManager::Register 0x7f77c0 / Unregister 0x7f9200 hooked, 11 ranges verified; Verify=0 Audit=1 / 已生效
[SyncArchiveIndex] audit ok: <entries> entries, <buckets> buckets, longest chain <N> (<x> ns per vanilla chain step), audit <t> ms
[SyncArchiveIndex] burst 1: <t> s wall; register=<n> (inserted .., already registered .., original ..) unregister=<n> (erased .., original ..); table .. entries; longest chain now ..
[SyncArchiveIndex] burst 1: rehash .., index rebuild .., verified .., mismatch 0; time in hooks <t> ms; vanilla chain steps avoided ~<n> -> ~<t> s at <x> ns/step
```

On DX11 the first line reads `active on CivilizationVI.exe: ... Register 0x7f65b0 / Unregister 0x7f7ff0 ...`.
Each burst of registrations / removals (2 s idle ends a burst) writes two `burst` lines. When the module is not active it writes
`未生效：... / NOT active: ... (reason)`; if the fast path is switched off at run time: `fast path OFF for the rest of the session: <reason>`.
