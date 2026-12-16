#pragma once

struct HookAPI;

// PolicyObsolescenceTiming —— 政策卡过期时机（NewFeature / GameRule 分类：会改变对局结果）
//
// 详见同目录 README.md。
//
// 默认行为（无开关，模块装上即生效）：
//   回合激活时，DoCulture 末尾那次 ObsoletePolicies（移除已过期的政策卡）延后到本回合的
//   宗教、伟人、城市、单位、总督、贸易等结算之后、[gameSignals+0x9d8] 信号派发之前执行。
//   于是本回合因市政完成而过期的卡，在本回合的城市 / 单位结算里仍然生效；玩家开始操作时槽位已空。
//
// 可选行为（游戏设置"回合中途完成市政时立即移除过期政策卡"，默认关）：
//   在回合激活之外完成市政（鼓舞、伟人、脚本等）时，立即移除被它淘汰的政策卡，
//   而不是等到下一次回合激活。设置由 Civ6Mod/Script/GameSetupBridge.lua 经
//   Lua 全局表 PolicyObsolescenceTiming.SetImmediate(bool) 传进来。
//
// 生命周期：GameCore 插件，每局 OnLoad 时 Init（核对入口字节、挂钩），OnUnload 时 Shutdown
// （钩子由 Loader 回收，这里只清状态）。
void PolicyObsolescenceTiming_Init(HookAPI* api);
void PolicyObsolescenceTiming_Shutdown();
