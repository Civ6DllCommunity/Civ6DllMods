# PolicyObsolescenceTiming

> 中文 | [English](README.en.md)

> 分类：**NewFeature / GameRule** · 返回 [工程总览](../../../../README.md)

政策卡过期时机。回合开始时因市政完成而过期的政策卡，原版在城市和单位结算**之前**就从槽里拿掉；
本模块把移除推迟到本回合的城市、单位等结算**之后**，所以这张卡在本回合的结算里仍然生效，玩家开始操作时槽位已空。
另有一个游戏设置（默认关）：回合中途完成市政时立即移除被淘汰的卡。

**会改变对局结果**，所以不放在 BugFix，而是放在 NewFeature 下新开的 `GameRule/`（改变游戏规则或结算时机的模块）。

**致谢**：这个功能（回合开始时延后移除、可选的回合中途立即移除）最早由工坊模组 [PolicyObsolescenceTweaks](https://steamcommunity.com/sharedfiles/filedetails/?id=3673097433)（c6se 版）实现，本模块的挂钩位置参考了它。代码依据游戏自身的机器码独立编写，不含它的任何代码或二进制。c6se 模组和 Civ6DllLoader 不能同时生效，本模块是给 Civ6DllLoader 用户的版本。

## 行为

| | 何时生效 | 开关 |
| --- | --- | --- |
| **默认** | 回合激活时：`DoCulture` 末尾那次 `ObsoletePolicies`（移除所有已过期的卡）延后到本回合的宗教、伟人点数、影响力、外交、城市、议会、间谍、资源、单位、总督、贸易、时代、逐城结算之后，`[gameSignals+0x9d8]` 信号派发之前执行 | 无，模块装上即生效（与本工程其他会改变结果的模块一致） |
| **可选** | 回合激活之外完成市政（鼓舞、伟人、脚本等）：立即调用 `ObsoletePolicies`。原版这些路径都不移除过期的卡，要等到下一次回合激活；装了本模块而不开这个选项时，等到下一次回合激活的城市、单位结算之后 | 游戏设置 → 高级选项 →「过期政策卡立即移除」，**默认关** |

不变的部分：研究（`DoResearch`）与金币（`DoTaxForGold`）在 `DoCulture` 之前结算，原版就已经吃到旧卡；文化本身在 `DoCulture` 里入账。
`GrantRandomCivics`（随机赠送市政）原版自己会立即调用 `ObsoletePolicies`，本模块不改它。

## 原版顺序

`GameCore::Player::TurnManager::DoTurnActivate`（0x3442f0）：

```
DoResearch、DoTaxForGold、Deal::Manager::DoTurn
Culture::DoCulture            (0x3443a3)  文化入账、市政完成；末尾 0x27dd20 调用 ObsoletePolicies
Religion、GreatPeoplePoints、Influence、Diplomacy、Cities::DoTurnActivate、Congress、Espionage、
Resources、Units::DoTurnActivate、Governors、Trade、Stats、Eras、逐城 City::TurnManager::DoTurnActivate、
资源维护、单位恢复移动 ……
Dispatch [gameSignals+0x9d8]  (0x34482a)  <- 本模块在这之前执行被延后的 ObsoletePolicies
Dispatch [gameSignals+0x9c0]  (0x344850)
UpdateInfluenceMap、AI
```

## 做法

五个函数入口钩子，不改函数体字节：

| 钩子 | 作用 |
| --- | --- |
| `DoTurnActivate` | 标记"正在回合激活"（按线程、可嵌套）；返回之后如果还有被延后的调用，在这里执行（兜底时机） |
| `DoCulture` | 标记"正在 DoCulture 里" |
| `ObsoletePolicies` | 回合激活期间由 `DoCulture` 发出的调用：记下 Culture 对象、不执行；其余调用照常执行 |
| `ProtoSignal<void(const T*)>::Dispatch` | 派发的正是 `[ms_pkCurrentGame]+0x280` 信号块的 `+0x9d8` 时，先执行被延后的调用（精确时机） |
| `SetCulturalProgress` | 可选功能：返回"本次完成了市政"、选项开着、且不在回合激活中时，立即调用 `ObsoletePolicies` |

被延后的调用绝不丢：同一次激活里第二个 Culture 被延后时先执行第一个；信号没等到就在 `DoTurnActivate` 返回后执行；
其他线程上的调用一律走原版。

## 定位与安全检查

本构建：`GameCore_XP2_FinalRelease.dll`，Steam 1.0.12.74（build 1331792），sha256 `4de40abf…3fbd4dc8`。

| 目标 | RVA | 修饰名（待 `rva_to_symbol` 核对） | 核对的入口字节 |
| --- | --- | --- | --- |
| `Player::TurnManager::DoTurnActivate` | `0x3442f0` | `?DoTurnActivate@TurnManager@Player@GameCore@@QEAAX_N@Z` | 14 |
| `Player::Culture::DoCulture` | `0x27da90` | `?DoCulture@Culture@Player@GameCore@@QEAAXXZ` | 14 |
| `Player::Culture::ObsoletePolicies` | `0x2829c0` | `?ObsoletePolicies@Culture@Player@GameCore@@QEAAXXZ` | 15 |
| `Player::Culture::SetCulturalProgress` | `0x284bb0` | `?SetCulturalProgress@Culture@Player@GameCore@@QEAA_NW4CivicTypes@3@V?$FixedPointT@$07@@@Z` | 14 |
| `ProtoSignal<void(const T*)>::Dispatch`（链接器合并的同形实例，符号库记为 `Unit::Instance` 那份） | `0x227580` | `?Dispatch@?$ProtoSignal@$$A6AXPEBVInstance@Unit@GameCore@@@ZU?$CollectorDefault@X@SignalBase@Message@3@@SignalBase@Message@GameCore@@QEAAXPEBVInstance@Unit@4@@Z` | 16 |
| 数据 `Context::Globals::ms_pkCurrentGame` | `0xb8aa68` | — | 由 `DoTurnActivate+0x521` 的 `mov rax, [rip+disp32]` 反解确认 |

| 层次 | 内容 | 不通过时 |
| --- | --- | --- |
| 地址 | 先 `ResolveByRvaEx(kHookImageGameCoreXP2, rva, kSectionImage)`（本构建原始 RVA，不经矫正）；入口字节不符再试 `HookRva(rva)`（Loader 按符号库重映射） | — |
| 入口字节 | 两条路得到的地址都必须以上表的字节开头 | 该目标不挂钩，日志写明 |
| 延后三件套 | `DoTurnActivate`、`DoCulture`、`ObsoletePolicies` 全部核对通过才挂钩；按"先执行者、后延后者"的顺序装，任一 `InstallHook` 失败时已装的钩子什么也不做 | 本模块不生效，过期时机同原版 |
| 精确时机 | 三件套都按**原始** RVA 匹配、`DoTurnActivate+0x521` 的操作数正好是 `ms_pkCurrentGame`、`Dispatch` 也按原始 RVA 匹配 | 改用兜底时机：`DoTurnActivate` 返回之后（仍在本回合的城市、单位结算之后，只是在回合开始信号之后） |
| 可选功能 | `SetCulturalProgress` 核对通过、Loader 有所需的 Lua 入口 | 选项不可用；`SetImmediate` 返回 false，延后不受影响 |

**为什么核对入口字节（与 [兼容性取址](../../../../README.md) 的默认做法不同）：** 这几个目标都在入口挂钩，而 Loader 同一地址只接受一个钩子；
入口已被别人改写时本模块本来就装不上。核对失败只关掉本模块（或其中的可选部分），不影响其他模块，日志写明是哪一个目标。
符号名取自本构建的社区 IDA 库、未经 `rva_to_symbol` 核对；评审时可运行：

```bash
tools\rva_to_symbol.exe -gamecore {0x3442f0,0x27da90,0x2829c0,0x284bb0,0x227580}
```

`Dispatch` 钩子会经过所有同形信号的派发；detour 第一步只判断"有没有被延后的调用"，没有时直接转给原函数。

## 游戏设置与 Lua

| 文件 | 内容 |
| --- | --- |
| `Civ6Mod/Data/GameSetup.sql` | `Parameters` 一行：`POLICY_OBSOLESCENCE_TIMING_IMMEDIATE`，bool，高级选项，默认 0；世界编辑器里隐藏 |
| `Civ6Mod/Text/GameSetup_Text.xml` | 选项名与说明（英文、简体中文），主菜单与对局都加载 |
| `Civ6Mod/Script/GameSetupBridge.lua` | gameplay 脚本：进入对局 / 读档时读 `GameConfiguration`，调用 `PolicyObsolescenceTiming.SetImmediate(on)` |

Lua 接口（只在 gameplay 环境注册，模块的延后部分生效时才有）：

```lua
PolicyObsolescenceTiming.SetImmediate(true)   -- 返回 true = 选项可用并已设置；false = SetCulturalProgress 没挂上，选项无效
```

只带插件 DLL、不带上面三个文件的模组：默认行为照常生效，可选功能保持关闭。

## 联机与存档

改变的是同步状态的结算时机，联机时所有玩家必须使用同一版本的插件。模块不写存档，读档后照常工作。
不要与其他改政策卡过期时机、挂钩同样入口的 DLL 模组同时启用（Loader 会拒绝第二个钩子，后加载的一方不生效）。

## 日志

```
[PolicyObsolescenceTiming] active: obsolete policy cards are removed after turn processing (timing=before post-units signal); immediate removal on mid-turn civic completion: available (game setup option, default off)
[PolicyObsolescenceTiming] immediate removal on mid-turn civic completion = 0
```

第二行在每次进入对局 / 读档、`GameSetupBridge.lua` 调用 `SetImmediate` 时写出。`Lua.log` 里同时有一行
`PolicyObsolescenceTiming|plugin=present|immediate=false|available=true`。
没有生效时会看到 `entry bytes do not match ...`、`InstallHook failed ...` 或 `NOT active ...`；
`timing=after DoTurnActivate (fallback)` 表示精确时机没能确认，用的是兜底时机。

## 测试

离线状态机测试（假 Loader + 假游戏函数，放在与真实 RVA 相同位置的 12 MB 假映像里，钩子换成调用表的槽位）：
回合激活的延后与执行顺序、`activate=false`、回合外调用、可选功能开 / 关 / 未完成市政、入口字节不符拒载、
Loader 重映射与兜底时机、全局地址未确认、`Dispatch` 或 `SetCulturalProgress` 字节不符、Loader 缺 Lua 入口、
非风云变幻规则集、钩子被拒、嵌套激活、两个 Culture、其他线程、`Shutdown`，35 项全部通过。

## 来源

移植自本模块作者此前的独立 Civ6DllLoader 插件（依据游戏自身代码独立编写，已在实机加载并有玩家使用）。
移植只换了接口层：日志前缀、Lua 接口改为全局表、游戏设置文件并入本工程的 `Civ6Mod/`；状态机逐行照搬。
