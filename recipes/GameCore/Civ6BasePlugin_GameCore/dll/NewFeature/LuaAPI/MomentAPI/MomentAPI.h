#pragma once

struct HookAPI;

// MomentAPI —— 自定义历史时刻的 Lua 接口（NewFeature / LuaAPI 分类）
//
//   CustomMoments.Create(playerID, momentTypeName, plotX, plotY [, instanceText]) -> boolean
//       把一条自定义历史时刻记录提交给引擎的 HistoryManager（真实 Timeline / 计分 / 通知）。
//
// 设计要点（详见本目录 README 与 Moments 创作者指南）：
//   · 只信任引擎实传的 this —— hook Manager 构造函数与 HandleMoment 抓真实 manager，
//     不做任何 pkGame 偏移猜测（偏移法曾导致静默 return 与崩溃）。
//   · 96 字节 moment 全零构造，+0 TypeHash 由 MakeHash(name) 生成；+72/+80/+88
//     写同一份手工长度前缀 UTF-8 buffer（引擎按 data-4 取长度）。
//   · Create 早于 hook 抓到 manager 时入队（16 槽），抓到后补发。
//
// 线程模型：OnLoad 与 Lua 回调都在游戏主线程。
// 依赖：HookAPI.h 与本仓库一致（两份 SHA256 已核对相同）。
void MomentAPI_Init(HookAPI* api);
void MomentAPI_Shutdown();
