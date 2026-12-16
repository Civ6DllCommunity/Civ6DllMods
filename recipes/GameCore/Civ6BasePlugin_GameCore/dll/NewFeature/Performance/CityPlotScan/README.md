# CityPlotScan

> 中文 | [English](README.en.md)

> 分类：**NewFeature / Performance** · 返回 [工程总览](../../../../README.md)

任何一格换了主人或改良，"城市拥有已改良的某资源"这类条件都会把全图逐格扫一遍，只为判断变化的那一格是不是自己城市的。
本模块让它只检查那一格，结果与原版逐位相同。

## 问题

`GameEffects::Requirements::CityHasResourceTypeImproved::OnPlotChanged`（0x9683e0）在每一次地块归属 / 改良变化的信号上，
对这个需求（`REQUIREMENT_CITY_HAS_RESOURCE_TYPE_IMPROVED`）的**每一个实例**都跑一遍。它在 0x9684a9 调用
`Map::CityPlots::GetPurchasedPlots`（0xeb40）——一次**全图扫描**，把属于本城的所有格子收进一个 vector——
然后只问一个问题：**变化的那一格**在不在这个 vector 里。

模组里这类条件很多时，一次地块事件就是约 10⁴ 次全图扫描；后期每回合有大量地块事件，过回合明显变慢。

## 做法

把 0x9684a9 这一处 5 字节 `call GetPurchasedPlots`（E8 rel32）经 Loader 的 `Patch` 改指到一个近端桩：

```
mov r9, r15        ; 变化的地块（OnPlotChanged 从 0x9683f2 起一直把它放在 r15）
mov rax, imm64     ; &Fast_GetPurchasedPlots
jmp rax            ; 返回地址仍是 0x9684ae
```

`Fast_GetPurchasedPlots` 用 `GetPurchasedPlots` **自己的判定**（同样两个虚调用、同样的 owner / city id / type 比较、
同样的 `i < N` 无符号范围）只检查 `i = GetIndex(plot)` 这一格，命中就用与原函数相同的压入代码（快路径或 `DoInsertValue`）
压入。调用方之后只判断这个 vector 里有没有 `GetIndex(plot)`，所以 `SetState` 的调用次数、顺序和参数都与原版相同；
vector 由调用方原来的释放代码释放，内存来自游戏自己的分配器。

两个虚表槽（地图的 `GetPlotUnchecked`、地块的 `GetCityAttributes`）在每次调用时都要等于核对过的函数，否则这次改跑原版
`GetPurchasedPlots`（计入 `plot_fallback`）。

## 定位与安全检查

| 层次 | 内容 | 不通过时 |
| --- | --- | --- |
| 地址 | `ResolveByRvaEx(kHookImageGameCoreXP2, rva, kSectionImage)`：本构建的原始 RVA，不经 SymbolMatch 矫正 | — |
| 函数入口 | 11 个函数的入口字节（`OnPlotChanged`、`GetPurchasedPlots`、`GetIndex`、`EditMap`、`GetPlotUnchecked`、`GetCityAttributes`、城市属性查找、`DoInsertValue`、`deallocate`、`SetState`、`EndTurn`）。入口被别人改成 `jmp` 但后面字节仍相符，算"已被其他插件挂钩"，不影响本模块（本模块不在入口挂钩） | 本模块不打补丁 |
| 函数体 | `OnPlotChanged` 调用点前后整段（0x9683ef..0x968549，含调用点本身 `E8 92 66 6A FF`）、`GetPurchasedPlots` 的整个判定循环 | 本模块不打补丁 |
| rel32 | 10 处相对地址：调用点 → `GetPurchasedPlots`、循环里的 `GetIndex` / `SetState` / `deallocate`、判定里的 `DoInsertValue`、`GetIndex` → `EditMap` → 当前游戏、属性查找的数组等 | 本模块不打补丁 |
| 打补丁 | `Patch` 被 Loader 拒绝（别的插件在这一段打了补丁或挂了钩）；或写入后读回的字节不对 | 不生效，日志说明 |
| 每次调用 | 两个虚表槽必须是核对过的函数 | 这次改跑原版 |
| 回合号 | 只用于每回合统计行；`EndTurn` 里读 `[ms_pkCurrentGame]+0xC0` 的指令核对通过才读 | 统计行写 `turn=-1`，修复照常 |

为什么用原始 RVA 而不是 `HookName`：要改的是函数**内部**的一条 call，SymbolMatch 只能矫正函数入口；调用点与周围代码只在这一个构建上成立，
靠整段字节 + rel32 核对确认。游戏更新后核对失败，本模块不打补丁，游戏按原版运行。函数名可以用 `tools/rva_to_symbol` 反查
（[PLUGIN_GUIDE §5.8](../../../../../../../docs/PLUGIN_GUIDE.md)），例如 `tools\rva_to_symbol.exe -gamecore 0x9683e0`。

**卸载时还原调用点（与 PLUGIN_GUIDE §6.3 的默认建议不同）。** Loader 不回滚补丁，而近端桩是本模块自己 `VirtualAlloc`
的内存，不还原就每局泄漏一块。所以 `CityPlotScan_Shutdown`（`OnUnload` 调用，此时 GameCore 仍映射、对局逻辑已停止）
做 `Unpatch` 并释放桩；还原不成功时宁可把桩留在原地。Loader 1.5.5 在 GameCore 卸载之后才释放插件模块，
所以即使不还原也不会跳进已释放的代码；还原让正确性不依赖这个顺序。

诊断参数（`cps::Config`，无运行时开关）：`VerifyPlotChanged=0`（前 N 次调用额外跑一遍原版全图扫描比对，不一致写日志）。

## 实测效果

数据来自原插件（同一份代码）在大型模组存档上的实测：后期一回合（巨作搜索已跳过），本模块与 Global 侧的
[SyncArchiveIndex](../../../../../../Global/Civ6BasePlugin/dll/NewFeature/Performance/SyncArchiveIndex/README.md) 一起把游戏核心时间从
**57.8 s 降到 33.5 s**。校验模式在游戏里比对了 500,000 次，0 次不一致。

原仓库的离线测试（在移植后的代码上重新跑过）：逐条转写的原版 `GetPurchasedPlots`、合成地图、经真实近端桩进入，
超过 10 万组（地块 × key × 地图）穷举比较，vector 内容与 `SetState` 调用序列全部一致，无内存泄漏。

## 来源

移植自 [civ6-performance](https://github.com/bingyang1132/civ6-performance)（MIT）的 `FastPlotChangedRequirement`
（`Civ6Perf_GameCore`），原插件依据游戏机器码独立编写。移植只换了接口层：去掉 ini、不写独立日志文件、
每回合统计行去掉巨作字段、只核对本修复用到的入口；补丁、桩、判定与回退逻辑逐行照搬。

## 日志

```
[CityPlotScan] loaded: OnPlotChanged call site 0x9684a9 -> filtered GetPurchasedPlots: on; turn numbers verified; one row per turn below
[CityPlotScan] turn=80 plot_calls=<n> plot_matched=<n> plot_ms=<t> plot_fallback=0 plot_verified=0 plot_mismatch=0
[CityPlotScan] call site restored (Unpatch)
```

每回合一行在下一回合第一次调用时写出，最后一行在退局时写出。没有生效时第一行是 `filtered GetPurchasedPlots: NOT ACTIVE (...)`，
前面还有一行 `未生效：...` 写明哪一项核对失败或补丁被拒。
