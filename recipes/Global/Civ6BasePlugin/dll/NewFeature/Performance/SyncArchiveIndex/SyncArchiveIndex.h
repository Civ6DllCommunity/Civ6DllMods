// SyncArchiveIndex.h —— 同步表注册/注销提速（读档与回合结算里 FGameSyncManager 的平方级链表遍历）。
// 详见同目录 README.md。
#pragma once

struct HookAPI;

// 在 Global 插件 OnLoad 里调用一次；Global 插件常驻进程，重复调用是空操作。
// 任何一项核对失败都只写日志并放弃挂钩，不影响其他模块。
void SyncArchiveIndex_Init(HookAPI* api);
