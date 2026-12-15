#pragma once

struct HookAPI;

// CityPlotScan —— 城市地块全图扫描修复（NewFeature / Performance 分类）
//
// 源：github.com/bingyang1132/civ6-performance（MIT）的 FastPlotChangedRequirement，
// 按本工程的模块规范移植。详见同目录 README.md。
//
// 固定行为，无运行时开关：
//   * CityHasResourceTypeImproved::OnPlotChanged 里那一次 GetPurchasedPlots（扫描全图）
//     改为只判断"变化的这一格是否属于本城"，结果逐位相同；
//   * 每个回合在 Loader 日志里写一行统计（调用次数 / 命中 / 耗时 / 回退次数）。
//
// 生命周期：GameCore 插件，每局 OnLoad 时 Init（打补丁），OnUnload 时 Shutdown
// （还原调用点、释放近端桩、写出最后一行统计）。
void CityPlotScan_Init(HookAPI* api);
void CityPlotScan_Shutdown();
