// PolicyObsolescenceTiming.cpp —— 政策卡过期时机。
//
// 原版 GameCore::Player::TurnManager::DoTurnActivate（0x3442f0）里的顺序：
//     ... DoResearch、DoTaxForGold、Deal::Manager::DoTurn，
//     Culture::DoCulture（0x3443a3）   <- 文化入账、市政完成，DoCulture 末尾（0x27dd20）调用
//                                         Culture::ObsoletePolicies() 把已过期的政策卡从槽里拿掉
//     宗教、伟人点数、影响力、外交、Cities::DoTurnActivate、议会、间谍、资源、
//     Units::DoTurnActivate、总督、贸易、统计、时代、逐城 City::TurnManager::DoTurnActivate、
//     资源维护、单位恢复移动……
//     信号 [gameSignals+0x9d8]（0x34482a）、信号 [gameSignals+0x9c0]（0x344850）、UpdateInfluenceMap、AI
// 所以本回合因市政完成而过期的卡，在城市和单位结算时已经不在了。
//
// 本模块：
//   1. 默认（无开关）：回合激活期间 DoCulture 发出的那次 ObsoletePolicies 调用被记下、不执行，
//      等城市 / 单位等结算完、[gameSignals+0x9d8] 信号派发之前再执行（这样回合开始的各个监听者
//      看到的已经是最终的槽位）。如果没等到这个信号（例如精确时机没能确认），就在 DoTurnActivate
//      返回之后执行 —— 过期的卡不会被漏掉。
//   2. 可选（游戏设置，默认关）：在回合激活之外完成市政时（鼓舞、伟人、脚本……；原版这些路径
//      都不调用 ObsoletePolicies，卡要等到下一次回合激活才移除），立即调用 ObsoletePolicies。
//      开关经 Lua 全局表 PolicyObsolescenceTiming.SetImmediate(bool) 传入。
//
// 只在函数入口挂钩，不改函数体字节。每个入口挂钩前核对本构建的入口字节（见 _Targets.h），
// 不符就不挂钩并写日志。
//
// 移植自本模块作者此前的独立 Civ6DllLoader 插件（依据游戏自身代码独立实现），状态机逐行照搬；
// 与原插件的差别：日志前缀改用模块名、Lua 接口改成全局表、结构改成本工程的模块形式。
#include "pch.h"
#include "HookAPI.h"
#include "PolicyObsolescenceTiming.h"
#include "PolicyObsolescenceTiming_Targets.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

// 模块名：日志前缀与 Lua 全局表名都用它（改名时只改这里和文件 / 文件夹名）。
constexpr const char* kModule = "PolicyObsolescenceTiming";

// ---- 原函数 ----
typedef void(__fastcall* FnDoTurnActivate)(void* turnManager, bool activate);
typedef void(__fastcall* FnCulture)(void* culture);
// 返回 bool（低字节 = 本次调用是否完成了这个市政）；第三个参数是按值传的 FixedPointT<8>，原样转发。
typedef uintptr_t(__fastcall* FnSetProgress)(void* culture, int civic, void* fixedProgress);
typedef void(__fastcall* FnDispatch)(void* signal, void* arg);

HookAPI* g_api = nullptr;
FnDoTurnActivate g_origDoTurnActivate = nullptr;
FnCulture g_origDoCulture = nullptr;
FnCulture g_origObsolete = nullptr;
FnSetProgress g_origSetProgress = nullptr;
FnDispatch g_origDispatch = nullptr;
void** g_ppCurrentGame = nullptr;   // &ms_pkCurrentGame；只有从代码确认过才非空

// ---- 状态 ----
// 回合处理在游戏线程上跑。所有状态都绑在进入 DoTurnActivate 的那个线程上；
// 其他线程上的调用一律走原版行为。
DWORD g_turnThread = 0;             // 当前在 DoTurnActivate 里的线程（0 = 没有）
int g_turnDepth = 0;                // 该线程上 DoTurnActivate 的嵌套深度
int g_cultureDepth = 0;             // 其中 DoCulture 的嵌套深度
void* g_deferredCulture = nullptr;  // 被延后的 ObsoletePolicies 调用所属的 Culture*
volatile LONG g_immediate = 0;      // 选项：回合激活之外完成市政时立即移除
bool g_immediateAvailable = false;  // SetCulturalProgress 钩子装上了

void Say(const char* fmt, ...) {
	if (!g_api || !g_api->Log) return;
	char msg[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	g_api->Log("[%s] %s", kModule, msg);
}

void ResetState() {
	g_turnThread = 0;
	g_turnDepth = 0;
	g_cultureDepth = 0;
	g_deferredCulture = nullptr;
	InterlockedExchange(&g_immediate, 0);
	g_immediateAvailable = false;
	g_ppCurrentGame = nullptr;
}

inline bool OnTurnThread() { return g_turnDepth > 0 && g_turnThread == GetCurrentThreadId(); }

void RunDeferred() {
	void* culture = g_deferredCulture;
	if (!culture) return;
	g_deferredCulture = nullptr;
	g_origObsolete(culture);
}

void* SignalAfterUnits() {
	if (!g_ppCurrentGame) return nullptr;
	char* game = static_cast<char*>(*g_ppCurrentGame);
	if (!game) return nullptr;
	char* signals = *reinterpret_cast<char**>(game + pot::kOffGameSignals);
	return signals ? signals + pot::kOffSignalAfterUnits : nullptr;
}

// ---- detour ----
void __fastcall Detour_DoTurnActivate(void* turnManager, bool activate) {
	const DWORD tid = GetCurrentThreadId();
	if (g_turnDepth > 0 && g_turnThread != tid) {   // 意外的第二个线程：不插手
		g_origDoTurnActivate(turnManager, activate);
		return;
	}
	const bool outermost = (g_turnDepth == 0);
	if (outermost) g_turnThread = tid;
	void* savedDeferred = g_deferredCulture;        // 只有嵌套激活时才非空
	g_deferredCulture = nullptr;
	++g_turnDepth;

	g_origDoTurnActivate(turnManager, activate);

	RunDeferred();                                  // 兜底：信号钩子没触发时在这里执行
	--g_turnDepth;
	g_deferredCulture = savedDeferred;
	if (outermost) g_turnThread = 0;
}

void __fastcall Detour_DoCulture(void* culture) {
	if (!OnTurnThread()) {
		g_origDoCulture(culture);
		return;
	}
	++g_cultureDepth;
	g_origDoCulture(culture);
	--g_cultureDepth;
}

void __fastcall Detour_ObsoletePolicies(void* culture) {
	if (OnTurnThread() && g_cultureDepth > 0) {
		// 回合激活期间由 DoCulture 发出：延后。
		if (g_deferredCulture && g_deferredCulture != culture) RunDeferred();   // 绝不丢掉一次
		g_deferredCulture = culture;
		return;
	}
	g_origObsolete(culture);
}

void __fastcall Detour_Dispatch(void* signal, void* arg) {
	if (g_deferredCulture && OnTurnThread() && g_cultureDepth == 0 && signal == SignalAfterUnits())
		RunDeferred();
	g_origDispatch(signal, arg);
}

uintptr_t __fastcall Detour_SetCulturalProgress(void* culture, int civic, void* fixedProgress) {
	const uintptr_t r = g_origSetProgress(culture, civic, fixedProgress);
	if ((r & 0xff) != 0 && g_immediate != 0 && !OnTurnThread()) g_origObsolete(culture);
	return r;
}

// ---- Lua：PolicyObsolescenceTiming.SetImmediate(bool) -> bool（选项是否可用）----
int __fastcall lSetImmediate(void* L) {
	if (!g_api) return 0;
	const bool on = g_api->LuaToBoolean(L, 1) != 0;
	InterlockedExchange(&g_immediate, (on && g_immediateAvailable) ? 1 : 0);
	Say("immediate removal on mid-turn civic completion = %d%s", g_immediate != 0 ? 1 : 0,
		(on && !g_immediateAvailable) ? " (requested, but SetCulturalProgress is not hooked)" : "");
	g_api->LuaPushBoolean(L, g_immediateAvailable);
	return 1;
}

// 每次 gameplay 脚本环境初始化都重挂一次。
void RegisterLuaGlobals(void* L) {
	if (!g_api || !L) return;
	g_api->LuaNewGlobalTable(L, kModule, 0, 1);
	g_api->LuaPushCFunctionField(L, -1, "SetImmediate", reinterpret_cast<void*>(&lSetImmediate),
		"PolicyObsolescenceTiming.SetImmediate");
	g_api->LuaPop(L, 1);
}

// ---- 取址与挂钩 ----
// 先按本构建的原始 RVA 取址（不经矫正）；不符再试 Loader 的重映射（HookRva）。两者都要求入口字节相符。
// *rawMatch = 原始 RVA 那一条匹配上了。
void* ResolveChecked(const pot::Target& t, bool* rawMatch) {
	*rawMatch = false;
	void* raw = g_api->ResolveByRvaEx(kHookImageGameCoreXP2, t.rva, kSectionImage);
	if (raw && memcmp(raw, t.bytes, t.len) == 0) {
		*rawMatch = true;
		return raw;
	}
	void* mapped = ResolveByHookInfo(g_api, kHookImageGameCoreXP2, HookRva(t.rva));
	if (mapped && mapped != raw && memcmp(mapped, t.bytes, t.len) == 0) {
		Say("%s: matched via loader remapping at %p (rva 0x%llx)", t.label, mapped,
			static_cast<unsigned long long>(t.rva));
		return mapped;
	}
	Say("%s: entry bytes do not match (raw %p, remapped %p, rva 0x%llx) - unsupported game build "
		"or entry already hooked by another plugin; not hooking", t.label, raw, mapped,
		static_cast<unsigned long long>(t.rva));
	return nullptr;
}

template <typename Fn>
bool Hook(const pot::Target& t, void* target, void* detour, Fn* original) {
	if (!g_api->InstallHook(target, detour, reinterpret_cast<void**>(original)) || !*original) {
		Say("InstallHook failed: %s at %p", t.label, target);
		*original = nullptr;
		return false;
	}
	return true;
}

// 精确时机需要 ms_pkCurrentGame 的地址：只在三个入口都按原始 RVA 匹配、且代码本身确认时使用。
void** ConfirmCurrentGame(void* doTurnActivate) {
	const unsigned char* insn = static_cast<const unsigned char*>(doTurnActivate) + pot::kOffLoadCurrentGame;
	if (insn[0] != 0x48 || insn[1] != 0x8B || insn[2] != 0x05) return nullptr;
	int32_t disp = 0;
	memcpy(&disp, insn + 3, sizeof(disp));
	const uintptr_t operand = reinterpret_cast<uintptr_t>(insn) + 7 + static_cast<intptr_t>(disp);
	const uintptr_t imageBase = reinterpret_cast<uintptr_t>(doTurnActivate) - pot::kDoTurnActivate.rva;
	return operand == imageBase + pot::kRvaCurrentGame ? reinterpret_cast<void**>(operand) : nullptr;
}

}  // namespace

void PolicyObsolescenceTiming_Init(HookAPI* api) {
	ResetState();
	if (!api) return;
	g_api = api;
	if (!HookAPI_RequireAll(api, &HookAPI::Log, &HookAPI::IsImageLoaded, &HookAPI::ResolveByRvaEx,
			&HookAPI::ResolveByRva, &HookAPI::InstallHook)) {
		Say("%s", "loader lacks a required entry - not active");
		return;
	}
	if (!api->IsImageLoaded(kHookImageGameCoreXP2)) {
		Say("%s", "GameCore XP2 is not the loaded ruleset - not active");
		return;
	}

	// 延后需要 ObsoletePolicies + DoCulture + DoTurnActivate 三个一起：只装一部分要么丢掉过期、
	// 要么什么也不改，所以先全部核对，再挂钩。
	bool rawObsolete = false, rawCulture = false, rawTurn = false;
	void* pObsolete = ResolveChecked(pot::kObsoletePolicies, &rawObsolete);
	void* pCulture = ResolveChecked(pot::kDoCulture, &rawCulture);
	void* pTurn = ResolveChecked(pot::kDoTurnActivate, &rawTurn);
	if (!pObsolete || !pCulture || !pTurn) {
		Say("%s", "NOT active: obsolete policy cards are removed at the vanilla time");
		return;
	}

	// 顺序要紧：先装负责执行的 DoTurnActivate 钩子，最后装负责延后的 ObsoletePolicies 钩子，
	// 任何时刻都不会出现"延后了却没人执行"。后面的失败只会让前面的钩子什么也不做（原版行为）。
	if (!Hook(pot::kDoTurnActivate, pTurn, reinterpret_cast<void*>(&Detour_DoTurnActivate), &g_origDoTurnActivate) ||
		!Hook(pot::kDoCulture, pCulture, reinterpret_cast<void*>(&Detour_DoCulture), &g_origDoCulture) ||
		!Hook(pot::kObsoletePolicies, pObsolete, reinterpret_cast<void*>(&Detour_ObsoletePolicies), &g_origObsolete)) {
		Say("%s", "NOT active: obsolete policy cards are removed at the vanilla time");
		return;
	}

	bool exactTiming = false;
	if (rawObsolete && rawCulture && rawTurn) {
		g_ppCurrentGame = ConfirmCurrentGame(pTurn);
		bool rawDispatch = false;
		void* pDispatch = g_ppCurrentGame ? ResolveChecked(pot::kDispatch, &rawDispatch) : nullptr;
		if (pDispatch && rawDispatch &&
			Hook(pot::kDispatch, pDispatch, reinterpret_cast<void*>(&Detour_Dispatch), &g_origDispatch))
			exactTiming = true;
		else
			g_ppCurrentGame = nullptr;
		if (!exactTiming)
			Say("%s", "could not confirm ms_pkCurrentGame / signal Dispatch from code - using fallback timing");
	}

	// 可选功能；缺了它不影响延后。
	const bool luaOk = HookAPI_RequireAll(api, &HookAPI::RegisterGameCoreScriptForGamePlay,
		&HookAPI::LuaNewGlobalTable, &HookAPI::LuaPushCFunctionField, &HookAPI::LuaPop,
		&HookAPI::LuaToBoolean, &HookAPI::LuaPushBoolean);
	if (luaOk) {
		bool rawProgress = false;
		void* pProgress = ResolveChecked(pot::kSetCulturalProgress, &rawProgress);
		g_immediateAvailable = pProgress &&
			Hook(pot::kSetCulturalProgress, pProgress, reinterpret_cast<void*>(&Detour_SetCulturalProgress), &g_origSetProgress);
		api->RegisterGameCoreScriptForGamePlay(&RegisterLuaGlobals);
	}

	Say("active: obsolete policy cards are removed after turn processing (timing=%s); "
		"immediate removal on mid-turn civic completion: %s",
		exactTiming ? "before post-units signal" : "after DoTurnActivate (fallback)",
		g_immediateAvailable ? "available (game setup option, default off)" :
		luaOk ? "unavailable (SetCulturalProgress not hooked)" : "unavailable (loader lacks Lua entries)");
}

void PolicyObsolescenceTiming_Shutdown() {
	// 钩子由 Loader 按 owner 回收；这里只清状态。原函数指针保留，万一卸载前还有调用也能走原版。
	ResetState();
	g_api = nullptr;
}
