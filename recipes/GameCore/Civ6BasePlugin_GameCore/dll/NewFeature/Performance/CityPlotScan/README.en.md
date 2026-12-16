# CityPlotScan

> English | [中文](README.md)

> Category: **NewFeature / Performance** · Back to [Project overview](../../../../README.md)

Whenever any plot changes owner or improvement, every "city has an improved resource" requirement scans the whole map plot by plot,
only to find out whether that one plot belongs to its city. This module makes it check that one plot; the result is bit-for-bit the same as vanilla.

## Problem

`GameEffects::Requirements::CityHasResourceTypeImproved::OnPlotChanged` (0x9683e0) runs on every plot ownership / improvement signal
for **every instance** of this requirement (`REQUIREMENT_CITY_HAS_RESOURCE_TYPE_IMPROVED`). At 0x9684a9 it calls
`Map::CityPlots::GetPurchasedPlots` (0xeb40) — a **whole-map scan** that collects every plot of its city into a vector —
and then asks a single question: is **the changed plot** in that vector?

With many such requirements in a mod, one plot event costs about 10⁴ whole-map scans; late in a game there are many plot events per turn,
and turn processing slows down noticeably.

## Approach

The 5-byte `call GetPurchasedPlots` (E8 rel32) at 0x9684a9 is redirected through the loader's `Patch` to a near stub:

```
mov r9, r15        ; the changed plot (OnPlotChanged keeps it in r15 from 0x9683f2 on)
mov rax, imm64     ; &Fast_GetPurchasedPlots
jmp rax            ; the return address is still 0x9684ae
```

`Fast_GetPurchasedPlots` applies **GetPurchasedPlots' own predicate** (the same two virtual calls, the same owner / city id / type comparisons,
the same unsigned `i < N` range) to `i = GetIndex(plot)` only, and on a hit pushes it with the same push code as the original
(fast path or `DoInsertValue`). The caller then only checks whether `GetIndex(plot)` is in the vector, so `SetState` is called with the same count,
order and arguments as in vanilla; the vector is released by the caller's own free, the memory comes from the game's allocator.

On every call the two vtable slots (the map's `GetPlotUnchecked`, the plot's `GetCityAttributes`) must hold the verified functions; otherwise that call
runs the original `GetPurchasedPlots` (counted as `plot_fallback`).

## Addressing and safety checks

| Layer | What | On failure |
| --- | --- | --- |
| Addresses | `ResolveByRvaEx(kHookImageGameCoreXP2, rva, kSectionImage)`: raw RVAs of this build, no SymbolMatch correction | — |
| Function entries | entry bytes of 11 functions (`OnPlotChanged`, `GetPurchasedPlots`, `GetIndex`, `EditMap`, `GetPlotUnchecked`, `GetCityAttributes`, the city-attribute lookup, `DoInsertValue`, `deallocate`, `SetState`, `EndTurn`). An entry replaced by another plugin's `jmp` with the following bytes still matching counts as "hooked by another plugin" and does not stop this module (it hooks no entry) | no patch |
| Function bodies | the whole of `OnPlotChanged` around the call site (0x9683ef..0x968549, including the call itself, `E8 92 66 6A FF`), the whole predicate loop of `GetPurchasedPlots` | no patch |
| rel32 | 10 relative operands: call site → `GetPurchasedPlots`, `GetIndex` / `SetState` / `deallocate` in the loop, `DoInsertValue` in the predicate, `GetIndex` → `EditMap` → current game, the arrays of the attribute lookup | no patch |
| Patching | the loader refuses `Patch` (another plugin patched or hooked this range), or the bytes read back differ | not active, logged |
| Every call | both vtable slots must be the verified functions | that call runs the original |
| Turn number | only for the per-turn row; read only if the `EndTurn` instructions that read `[ms_pkCurrentGame]+0xC0` check out | rows say `turn=-1`, the fix works as usual |

Why raw RVAs rather than `HookName`: what is changed is a call **inside** a function, and SymbolMatch only corrects function entries; the call site and
its surroundings only hold for this one build and are confirmed by whole-range byte and rel32 checks. After a game update the checks fail, no patch is
applied and the game runs as vanilla. Function names can be looked up with `tools/rva_to_symbol`
([PLUGIN_GUIDE §5.8](../../../../../../../docs/PLUGIN_GUIDE.md)), e.g. `tools\rva_to_symbol.exe -gamecore 0x9683e0`.

**The call site is restored at unload (unlike the default advice of PLUGIN_GUIDE §6.3).** The loader does not roll back patches, and the near
stub is memory this module `VirtualAlloc`s itself; without restoring, one block would leak per game. So `CityPlotScan_Shutdown` (called from
`OnUnload`, GameCore still mapped, gameplay stopped) calls `Unpatch` and frees the stub; if restoring fails the stub is left in place.
Loader 1.5.5 frees plugin modules only after GameCore is unloaded, so even without restoring nothing would jump into freed code; restoring keeps
correctness independent of that order.

Diagnostic parameter (`cps::Config`, no runtime switch): `VerifyPlotChanged=0` (the first N calls also run the original whole-map scan and compare; differences are logged).

## Measured effect

Measured with the original plugin (same code) on a large modded save: one late-game turn (great-work search already skipped) went from
**57.8 s to 33.5 s** of GameCore time with this module and the Global-side
[SyncArchiveIndex](../../../../../../Global/Civ6BasePlugin/dll/NewFeature/Performance/SyncArchiveIndex/README.en.md) together. In verify mode 500,000 in-game calls
were compared, 0 mismatches.

The original repository's offline tests (re-run against the ported code): a transcription of vanilla `GetPurchasedPlots`, synthetic maps, entry
through the real near stub, more than 100,000 exhaustive (plot × key × map) cases; vector contents and `SetState` call sequences all identical, no leaks.

## Source

Ported from `FastPlotChangedRequirement` (`Civ6Perf_GameCore`) of [civ6-performance](https://github.com/bingyang1132/civ6-performance) (MIT),
an independent implementation written against the game's machine code. Only the interface layer changed: no ini, no separate log file,
no great-work fields in the per-turn row, only the entries this fix uses are checked; patch, stub, predicate and fallback logic are carried over line by line.

## Log

```
[CityPlotScan] loaded: OnPlotChanged call site 0x9684a9 -> filtered GetPurchasedPlots: on; turn numbers verified; one row per turn below
[CityPlotScan] turn=80 plot_calls=<n> plot_matched=<n> plot_ms=<t> plot_fallback=0 plot_verified=0 plot_mismatch=0
[CityPlotScan] call site restored (Unpatch)
```

A turn's row is written at the first call of the next turn, the last row when leaving the game. When not active the first line reads
`filtered GetPurchasedPlots: NOT ACTIVE (...)`, preceded by a `未生效：... / NOT active: ...` line naming the failed check or the refused patch.
