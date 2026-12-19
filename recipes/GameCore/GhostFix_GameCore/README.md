# GhostFix · 玩家连接状态修正（GameCore）

> 中文 | [English](README.en.md)

与 [Global 插件](../../Global/GhostFix/README.md) 成对使用。构建命令、适用版本与联机检查见该页。本工程从同一示例的 [common](../../Global/GhostFix/common/) 目录引用消息定义和映像检查。

[插件入口](dll/ghostfix_core_plugin.cpp)核对 HookAPI 与 XP2 映像，通过 Loader 的 HookName 解析 `GameCore::Messages::PlayerConnectionChange::Execute`，检查入口及玩家编号、踢人标记两处字段读取指令，再用 Loader 的 InstallHook 注册回调。

只在当前 epoch、请求序号和玩家编号均匹配，且 Global 确认仍有踢人标记时，将该消息的 `m_bkicked` 清零，随后调用原函数。未标记、无应答或旧局消息均保留原值。开启 Loader 调试日志后，`PCC m_bkicked -> 0` 表示确实发生了修正，不是每次踢人必有的加载标记。

退局先撤销玩家查询资格，再通知 Global 停止。PCC 挂钩由 Loader 随本局模块回收。检查时应覆盖已标记和未标记两个玩家、连续开局、上局应答迟到及缺少 Global 的情况。
