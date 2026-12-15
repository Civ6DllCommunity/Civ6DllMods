# MomentAPI

> 分类：NewFeature / LuaAPI · 返回 [工程总览](../../../README.md)

给模组作者补上「记录自定义历史时刻」的 Lua 接口。

## 为什么需要

原版 `Moments` 表可以用 SQL 注册新类型，但没有任何运行时入口能把一条自定义时刻写进 Timeline（记录 / 时代得分 / 通知）。本模块暴露一个 Lua 全局函数，让 Gameplay 脚本在条件成立时提交记录。

## 接口

```lua
CustomMoments.Create(playerID, momentTypeName, plotX, plotY [, instanceText]) --> boolean
```

| 参数 | 含义 |
| --- | --- |
| `playerID` | 触发玩家 ID |
| `momentTypeName` | `Moments` 表里的类型名字符串，C++ 内用 `MakeHash` 转成 TypeHash |
| `plotX`, `plotY` | 关联地块坐标；不关心时传 `-9999` |
| `instanceText` | 可选。Lua 侧已拼好占位符的成品 UTF-8 句子；不传则引擎按 plot 地名兜底 |

## 最短示例：建立首座城市时解锁

监听城市建成事件，用「玩家城市数 ≤ 1」限定只有第一座城触发，然后调用 `Create`：

```lua
local MOMENT_TYPE = "MOMENT_CUSTOM_FIRST_CITY";

function OnFirstCityBuilt(playerID, cityID, cityX, cityY)
    local pPlayer = Players[playerID];
    if pPlayer == nil then return; end

    -- CityBuilt 触发时城市已计入列表，所以首城时 count == 1
    local cities = pPlayer:GetCities();
    if cities == nil or cities:GetCount() > 1 then return; end

    CustomMoments.Create(playerID, MOMENT_TYPE, cityX, cityY);
end

GameEvents.CityBuilt.Add(OnFirstCityBuilt);
```

`MOMENT_CUSTOM_FIRST_CITY` 需先用 SQL 在 `Moments` 表注册（见下方教程）。想带动态文案时，把拼好的成品句子作为第 5 个参数传入即可。

## 引擎侧：一条记录是怎么写进去的

引擎 `GameCore::Game::History::Manager::HandleMoment(manager, moment)` 是唯一真正写入 Timeline 的入口。本模块 hook 它拿到真实 `manager` 与 trampoline，然后手工构造一个 96 字节 moment 提交：

```
+0x00  uint32  TypeHash        = MakeHash(momentTypeName)
+0x04  int32   ActingPlayer
+0x08  int32   PlotX
+0x0C  int32   PlotY
+0x10  int32   Turn             = -1
+0x48  ptr     Localization::String*  ┐
+0x50  ptr     同上（同一指针）      ├ 三份必须同指针
+0x58  ptr     同上（同一指针）      ┘
其余字节全零（+0x20..+0x5F 不清零会导致引擎误读）。
```

`instanceText` 用手工长度前缀 buffer：`raw = malloc(len+64)`，`raw+28` 写 `uint32` 长度，`raw+32` 起是文本，`textPtr = raw+32`，使 `textPtr-4` 正好是长度——符合引擎 String 的负偏移读取约定。无文本时用单个空格（空串会触发引擎 plot 兜底并替换 +72，伪造 buffer 被析构会堆破坏）。

## Manager 的获取

模块只使用引擎实传的 `this`，两级 hook：

- hook Manager 构造函数，开局早期抓真实 `manager`（1.5.5 RVA `0x2120B0`）
- hook HandleMoment 作兜底并拿 trampoline（Final RVA `0x2132C0`）

若 Lua 调用早于 hook 抓到 manager，请求进 16 槽队列，抓到后 `FlushPending` 补发。

## 目标与取址

| 目标 | 方式 | AOB |
| --- | --- | --- |
| `GameCore::Game::History::Manager::HandleMoment` | `HookName` + RVA + AOB | 24 字节，唯一 |
| `GameCore::Game::History::Manager::Manager` | `HookName` + RVA + AOB | 24 字节，唯一 |

1.5.5 的 `HookName`/`HookRva` 只收 1 个参数，AOB 兜底用 `ResolveByPattern` 独立调用。

## 依赖

总 `dllmain.cpp` 的 `HookAPI_RequireAll` 未覆盖本模块额外需要的 4 个入口，`MomentAPI_Init` 里单独检查：`ResolveByPattern` / `LuaType` / `LuaToInteger` / `LuaCheckLString`。任缺其一则本模块跳过，不影响其它模块。

## 注册环境

用 `RegisterGameCoreScriptForGamePlay` 把 `CustomMoments` 全局表挂到 **gameplay** Lua state（每局重建），UI 环境没有此接口。

## 配套示例与完整教程

本模块只提供 C++ 记录入口。实际新增一个历史时刻还需 SQL 定义类型、文本 XML 与触发脚本——完整六步教程见模组自带的 `Custom_History_Moment_Guide.md`（随 Custom History Moment 模组分发）。

## 日志

```
[MomentAPI] hooked HandleMoment @ ... (trampoline ...)
[MomentAPI] hooked Manager ctor @ ... (manager source, trampoline ...)
[MomentAPI] CustomMoments.Create registered (gameplay lua_State=...)
[MomentAPI] loaded
```
