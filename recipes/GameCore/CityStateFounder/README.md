# DynamicCityState

[English](README.en.md)

XP2 单机 Gameplay 示例。按文明类型和坐标在对局中建立城邦。优先激活身份匹配的休眠槽，找不到时登记空白关闭槽，允许同文明占用不同槽位。不改开局城邦数量，不要求开启蛮族氏族。

## 构建

在本仓库根目录使用 VS 2022 x64 开发命令行构建。只需要本仓库的 include 目录和本示例的源码。

```bat
msbuild recipes\GameCore\CityStateFounder\dll\CityStateFounder.vcxproj /p:Configuration=Release /p:Platform=x64
```

通过 HookAPI 解析 XP2 函数，接受 Loader 报告的同版本或跨版本匹配。参考 RVA 交由 Loader 校正，不直接加到模块基址。29 个函数中 27 个有符号名，两个无名文本设置函数依赖地址映射。符号与地址结果冲突或必需入口不可用时不注册接口。唯一的数据地址使用 tools/aobgen.py 生成的 RIP 相对引用，必须唯一命中。

调用前检查存活玩家与全局、城邦列表，允许零城邦。若返回 layout，请停止建邦。函数重定位无法校正对象字段偏移，XP2 玩家、事件、城市和 AI 结构变化仍需重新核对。分发请保留 LICENSE.txt。

将 x64/Release/DynamicCityState.dll 放入启用模组的 Binaries/Win64/Plugins/GameCore/，使用 Civ6DllLoader 加载。通过 ImportFiles 导入 DynamicCityState.lua，从自己的 Gameplay 脚本 include。运行无需原建邦 MOD、建邦使节、UI 或额外框架。

游戏界面另有一份玩家配置。若要在原生界面显示动态城邦，请用 ImportFiles 导入 DynamicCityStateUI.lua，并通过 AddUserInterfaces（Context 为 InGame）加载同名 XML。它在建邦和读档后同步身份与颜色，不替换界面。仅使用 Gameplay 时可省略，界面上的身份可能为空。

读档时，引擎可能保留城市和使者但丢失配置。示例仅对已登记、存活、仍拥有记录位置城市的城邦恢复配置，遇到冲突身份则跳过。

## 调用

在地图和玩家初始化后调用，传入存活主要文明的玩家 ID、城邦文明类型名和空地坐标。此示例仅接受无主、无单位且通过玩家建城判定的格子。

```lua
include("DynamicCityState")
local ok, reason, slot, created = DynamicCityStateFound(majorID, "CIVILIZATION_AKKAD", x, y)
print(ok, reason, slot, created)
```

成功要求身份登记、原生激活、颜色、目标城市与归属、城防、文本、能力、AI 回合任务、双向接触与接收使者资格都通过。示例不扣单位、不额外赠送使者，也不提供网络同步。网络对局返回 network。

失败时 reason 表示阶段。slot 非空表示已经认领槽位，可能发生不可逆操作。created 表示已确认目标格出现归属正确的城市。异常时未确认不代表没有发生。不要自动重试。未完成的槽位保持隔离。读档只检查仍归原主的已确认城市，不重放建城或外交操作。

## 验证

在此目录用 64 位 Python 运行 `python tests/loader.py <DLL路径>`，模拟符号数据库、地址冲突、缺失和重复匹配。运行 lua tests/founding.lua（Lua 5.1，模拟引擎）。实机请用 XP2 零城邦、关闭氏族的新单机局，先试占用格，再在两个相隔足够远的空格建立同文明城邦，核对独立槽位、颜色、城防、外交与使者，完全重启后读档并推进回合。
