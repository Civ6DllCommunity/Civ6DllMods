# GhostFix · 局域网断线玩家移除（Global）

> 中文 | [English](README.en.md)

风云变幻 LAN 对局中，房主踢出已断线的玩家后，会话可能一直等不到对方确认，导致席位仍被占用、回合无法结束。本例在房主进程内调用原生离开流程，并与 [GameCore 插件](../../GameCore/GhostFix_GameCore/README.md) 配合处理该玩家的连接状态。客机无需运行这两个插件。插件不会主动选择或踢出玩家。

## 构建与使用

在仓库根目录的 VS 2022 开发者 PowerShell 中执行。需要 v143（含 MASM）、Windows SDK 和 C++20。两个工程直接使用本仓 `include/HookAPI.h`，无需修改解决方案。

```powershell
msbuild recipes/Global/GhostFix/dll/GhostFix.vcxproj /p:Configuration=Release /p:Platform=x64
msbuild recipes/GameCore/GhostFix_GameCore/dll/GhostFix_GameCore.vcxproj /p:Configuration=Release /p:Platform=x64
```

按[插件指南](../../../docs/PLUGIN_GUIDE.md)准备启用公共 Loader 的测试模组。将 `x64/Release/` 中两份产物分别放到模组下的对应位置。

| 路径 | 职责 |
|---|---|
| `Binaries/Win64/Plugins/Global/CCBGhostFix.dll` | EXE 会话、原生 PlayerLeft、AI 接管 |
| `Binaries/Win64/Plugins/GameCore/CCBGhostFixCore.dll` | 本局玩家查询、PlayerConnectionChange（PCC） |

保留原插件名供 Loader 按文件名去重。不要改名并装，也不要混用不同来源的一对 DLL。验证时只启用一份实现，并从 Loader 日志核对实际路径。示例不附带游戏文件、Loader 或可直接订阅的模组。

## 生命周期

Global 通过 Loader 的 InstallHook 注册 5 个 EXE 入口。[Win64 转发代码](dll/entry.asm)保留整数、浮点和栈参数，交给 Loader 提供的原函数。本机 XP2 插件完成 Ready / Challenge / Accepted 应答前，入口只转发。每局生成新的 epoch，消息仅在本机同步传递，不跨模块保存游戏对象指针。

[修复逻辑](dll/ghostfix_core.cpp)记录踢人事件，由 Core 确认玩家。先从回调或网络管理器取得会话，仅有待处理的踢人请求且找不到会话时才在后台查找匹配的对象。强制离开期间临时用 Patch / Unpatch 调整 PlayerLeft 内部 3 处分支，写入前逐处校验，完成后逆序撤回。写入不全时取消修复，恢复被拒绝时停止后续修复并需要重启游戏。临时修改对整个进程生效，需实测同时离开的场景。

退局收到 End 后，Global 停用回调逻辑，通知线程退出，等待完成再清理本局状态。Loader 管理进程常驻的 EXE 挂钩和随局卸载的 PCC 挂钩。为覆盖迟到的 PCC，本局最多保留 8 个踢人标记，每个有效 5 分钟。期间同一席位重连需单独回归。

## 适配与检查

适用于 Windows x64、DX11 / DX12 和风云变幻。用 rva_to_symbol 核对的 10 个[EXE 函数](dll/ghostfix_exe_layout.h)以 HookInfoExe 和 HookRva 提供参考键，由 Loader 的 SymbolMatch 解析实际地址。Core 按符号名请求 PCC。无需游戏构建号或文件哈希白名单。

从构造函数读取会话虚表，网络管理器必须由两条独立引用指向同一位置。检查[映像范围与页属性](common/ghostfix_target.h)、虚表槽位、玩家槽位读写函数、关键指令和 PCC 字段。符号缺失、入口冲突或布局不符时可能停用修复。游戏更新后若激活失败，按[仓库约定](../../../AGENTS.md)复核相应函数体。

1. 房主进入 LAN 对局后查看日志中的 `CCBGhostFix: activated` 和 `hooks=5`。仅出现 `Global ready` 不能证明局内激活。
2. 先验证正常断线重连，再踢出断线的客机，确认席位移除、AI 接管、回合继续与读档。另测同时离开和同一席位重连。
3. 回到主菜单，检查 `stopped` 中 patches、threads、callbacks 归零。再次开局确认 epoch 已更换，旧标记没有沿用。详细回调日志需要打开 Loader 调试开关。
