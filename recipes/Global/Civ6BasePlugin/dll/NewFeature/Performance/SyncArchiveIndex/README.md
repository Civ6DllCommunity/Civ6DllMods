# SyncArchiveIndex

> 中文 | [English](README.en.md)

> 分类：**NewFeature / Performance** · 返回 [工程总览](../../../../README.md)

修改器一多，读档、过回合、退回主菜单都会被一张登记表拖慢。本模块让这张表的查找不再逐个比较，表本身一个字节都不改。

## 问题

游戏给每个单位、城市、玩家，以及**每一个修改器（modifier）**都建一个同步存档对象（`FAutoArchive`），
创建时把它的 64 位 id 登记到 exe 里的 `FGameSyncManager`，销毁时注销。登记表是
`FGameSyncManager+0x10` 处的 `eastl::hash_map<uint64_t, FAutoArchive*>`，桶号 = id 的**低 32 位** % 桶数。

GameCore 给修改器编 id 时，序号放在**高 32 位**，低 32 位固定（player = -1、type = 0x45），
于是所有修改器挤进**同一个桶**，变成一条几万长的链表：

| 操作 | 原版 | 链长 N 时 |
| --- | --- | --- |
| 登记一个新 id（`Register`） | 两次内联 find + `DoInsertKey` 查重，沿链比较 3 遍 | O(N) |
| 注销（`Unregister`） | find + `erase` 找前驱，沿链 2 遍 | O(N) |
| 一次读档 / 一个回合 | 成千上万次登记与注销 | **O(N²)** |

大型模组后期，读档要多花几十秒，回合结算和退回主菜单也明显变慢。

## 做法

挂钩 `FGameSyncManager::Register`（虚表槽 0）和 `Unregister`（槽 1），旁边维护一份
`key → {节点, 前驱}` 的索引，查重和找前驱直接查索引，不再走链。

- **表本身完全不改**：同样的桶函数、同样的节点、同样的链表顺序；`GetRehashRequired` → `operator new[]` →
  `DoRehash`、`deallocate` 的调用顺序和参数与原版一致，扩容时机也一致。凡是遍历这张表的代码
  （联机同步校验、快照）看到的都和原版一模一样。
- **原版只打一行日志就返回的分支**（对象没有 id、id 冲突、注销未登记的对象）以及任何意外情况，都交给原函数。
- 与反汇编的逐条对应写在 `SyncArchiveIndex_Core.h` 的注释里。

## 定位与安全检查

| 层次 | 内容 | 不通过时 |
| --- | --- | --- |
| 地址 | DX11 / DX12 两个 exe 各一张 RVA 表（`SyncArchiveIndex_Targets.h`），`GetImageInfo` 取基址 + RVA，不经 SymbolMatch 矫正 | — |
| 字节核对 | 11 段字节的 FNV-1a 64 哈希：`Register`、`Unregister`、`Erase`、`DoInsertKey`、`operator[]`、`DoRehash`、`GetRehashRequired` 及其素数表、分配 / 释放入口、确定表布局的构造函数；外加虚表槽 0/1 必须指向 `Register` / `Unregister` | 一个钩子都不装，日志写明哪一段不符、入口是否已被别的插件改成 `jmp` |
| 挂钩 | `InstallHook` 被拒（地址已被其他插件占用） | 不生效；已装上的 detour 原样转给原函数 |
| 每次操作前 | 索引指纹（桶数组指针 / 桶数 / 元素数）与表比对；桶头检查发现"没看到的插入" | 从表重建索引 |
| 表本身不一致 | 重建时发现重复 key、节点在错误的桶、节点数与计数不符 | 本次会话关闭快速路径，之后全部走原函数 |
| Audit | 每一波操作开始前，整张表与索引全量比对一次 | 关闭快速路径 |
| 内存不足 | 索引自身分配抛异常 | 关闭快速路径（此时表一定处于一致状态，见源码注释） |

为什么用原始 RVA 而不是 `HookName` / `ResolveByRva`：要核对的是整段函数体和函数内部的偏移，它们只在这一个构建上成立；
字节核对本身就是"这是不是那个函数"的判据。游戏更新后哈希不符，本模块不装，游戏按原版运行。
函数名可以用 `tools/rva_to_symbol` 反查（[PLUGIN_GUIDE §5.8](../../../../../../../docs/PLUGIN_GUIDE.md)），例如
`tools\rva_to_symbol.exe -dx12 0x7f77c0`。

入口哈希包含序言，所以若别的插件先挂了 `Register` / `Unregister`，本模块会判定不符并放弃（PLUGIN_GUIDE §5.9 说的情形）：
这只让本模块降级为原版，不影响其他模块。

诊断参数（`sf::Config`，无运行时开关）：`Verify=0`（前 N 次操作额外用原版遍历交叉核对）、`Audit=1`、`BurstGapMs=2000`。

## 实测效果

数据来自原插件（同一份代码）在大型模组存档上的实测：

| 场景 | 原版 | 装后 |
| --- | --- | --- |
| 读档 | 143 s | **79 s**（反序列化阶段 69.3 s → 13.2 s） |
| 后期一回合（巨作搜索已跳过；本模块与 [CityPlotScan](../../../../../../GameCore/Civ6BasePlugin_GameCore/dll/NewFeature/Performance/CityPlotScan/README.md) 一起） | 57.8 s | **33.5 s** |

校验模式在游戏里比对了约 74,000 次登记 / 注销，0 次不一致。原仓库的离线测试（在移植后的代码上重新跑过）把同一条
随机操作流分别交给原版模型和本模块，每步比较返回值、辅助函数调用序列和整张表（含 12 万条目、16 次扩容的大表），全部一致。

## 来源

移植自 [civ6-performance](https://github.com/bingyang1132/civ6-performance)（MIT）的 `Civ6Perf_SyncFix`，
原插件依据游戏机器码独立编写。移植只换了接口层：去掉 ini（诊断参数取原发行版默认值）、不写独立日志文件、
不在卸载时写会话汇总；挂钩、核对、索引维护与降级逻辑逐行照搬。

## 日志

```
[SyncArchiveIndex] active on CivilizationVI_DX12.exe: FGameSyncManager::Register 0x7f77c0 / Unregister 0x7f9200 hooked, 11 ranges verified; Verify=0 Audit=1 / 已生效
[SyncArchiveIndex] audit ok: <条目数> entries, <桶数> buckets, longest chain <N> (<x> ns per vanilla chain step), audit <t> ms
[SyncArchiveIndex] burst 1: <t> s wall; register=<n> (inserted .., already registered .., original ..) unregister=<n> (erased .., original ..); table .. entries; longest chain now ..
[SyncArchiveIndex] burst 1: rehash .., index rebuild .., verified .., mismatch 0; time in hooks <t> ms; vanilla chain steps avoided ~<n> -> ~<t> s at <x> ns/step
```

DX11 下第一行是 `active on CivilizationVI.exe: ... Register 0x7f65b0 / Unregister 0x7f7ff0 ...`。
每一波连续的登记 / 注销（空闲 2 秒算一波结束）写两行 `burst`。没有生效时写 `未生效：...（原因）`；
运行中关闭快速路径时写 `fast path OFF for the rest of the session: <原因>`。
