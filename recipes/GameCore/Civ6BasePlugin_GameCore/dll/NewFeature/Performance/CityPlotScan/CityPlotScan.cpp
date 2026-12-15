// CityPlotScan.cpp —— 城市地块全图扫描修复。
//
// GameEffects::Requirements::CityHasResourceTypeImproved::OnPlotChanged（0x9683e0）在每次地块归属 /
// 改良变化的信号上、对这个需求的每一个实例都跑一遍，而它调用 Map::CityPlots::GetPurchasedPlots（0xeb40）
// ——一次全图扫描——只是为了判断**变化的那一格**是否属于它的城市。我们把 0x9684a9 处的这次调用
// （5 字节 E8 rel32，经 Loader 的 Patch 改写，卸载时 Unpatch 还原）重定向到 Fast_GetPurchasedPlots：
// 用 GetPurchasedPlots 自己的判定只检查这一格，并用游戏自己的 DoInsertValue 压入。SetState 的调用次数、
// 顺序和参数都与原版相同（论证见下面 Fast_GetPurchasedPlots 前的注释）。
//
// 挂任何东西之前先核对每一个地址：函数入口字节、契约依赖的精确指令（调用点）以及把它们串起来的
// rel32 操作数。任何意外 -> 本模块不安装，原因写进日志（失败即关闭）。
//
// 移植自 github.com/bingyang1132/civ6-performance（MIT）plugins/GameCore/src/Civ6Perf_GameCore.cpp（0.1.0）
// 的 FastPlotChangedRequirement 部分。与原插件的差别：没有 ini（VerifyPlotChanged 取发行版默认 0，见
// cps::Config）、不写独立日志文件（全部进 Loader 日志，前缀 [CityPlotScan]）、每回合统计行去掉了巨作字段、
// 只核对本修复用到的入口（原插件还核对巨作相关入口）。补丁、桩、判定与回退逻辑逐行照搬。
#include "pch.h"
#include "HookAPI.h"
#include "CityPlotScan.h"
#include "CityPlotScan_Targets.h"
#include "CityPlotScan_Core.h"
#include <intrin.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// ---- 游戏结构与函数类型 ----
struct GameVec {             // OnPlotChanged 在 [rsp+20h] 构造的 eastl::vector<int>
	int32_t* begin;
	int32_t* end;
	int32_t* cap;
	void* alloc;             // eastl::allocator（无状态；0x36e20 不看它）
};
struct PlotKey {             // GetPurchasedPlots 的第二个参数，0x968464..0x968480 构造
	int16_t player;          // 与 (int16)(int8)attr[+0x1c] 比较   （0xeb95）
	int16_t type;            // 必须是 2                           （0xeb9f）
	int32_t id;              // 与 attr[+0xc] 比较                  （0xeb9a）
};
static_assert(sizeof(GameVec) == 0x20 && sizeof(PlotKey) == 8, "layouts");
typedef long long(__fastcall* FnGetPurchasedPlots)(void* cityPlots, const void* key, void* vec);
typedef int(__fastcall* FnGetIndex)(const void* plot);
typedef void*(__fastcall* FnGetPlot)(void* map, unsigned index);
typedef const char*(__fastcall* FnGetAttrs)(const void* plot);
typedef void(__fastcall* FnDoInsert)(void* vec, int32_t* pos, const int32_t* value);
typedef void(__fastcall* FnVecFree)(void* alloc, void* p, size_t bytes);

// ---- 状态（每次 Init 重置；GameCore 插件随每次 GameCore 加载重新加载）----
HookAPI* g_api = nullptr;
cps::Config g_cfg;
cps::TurnStats g_stats;
void* const volatile* g_ppCurrentGame = nullptr;   // 从代码确认过才非空
FnGetPurchasedPlots g_gpp = nullptr;      // 0xeb40，原函数（校验模式 / 回退）
FnGetIndex g_getIndex = nullptr;          // 0x5f2d0
FnDoInsert g_doInsert = nullptr;          // 0x34df40
FnVecFree g_vecFree = nullptr;            // 0x36e20
const void* g_expGetPlot = nullptr;       // 0x52f40：地图虚表槽必须是它
const void* g_expGetAttrs = nullptr;      // 0x5f090：地块虚表槽必须是它
unsigned char* g_plotSite = nullptr;      // 打着补丁时 = 0x9684a9
unsigned char* g_plotStub = nullptr;      // 打着补丁时 = 近端桩（VirtualAlloc）
bool g_plotPatched = false;
volatile LONG64 g_plotVerifyLeft = 0;
volatile LONG g_plotMismatchLogged = 0;
const LONG kMaxMismatchLines = 20;

void Say(const char* fmt, ...) {
	if (!g_api || !g_api->Log) return;
	char msg[1800];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	g_api->Log("[CityPlotScan] %s", msg);
}

// 每回合一行（原插件写进自带日志文件，这里进 Loader 日志）。
void WriteTurnRow(const cps::TurnRow& r, double plotMs) {
	using namespace cps;
	Say("turn=%d plot_calls=%lld plot_matched=%lld plot_ms=%.1f plot_fallback=%lld plot_verified=%lld plot_mismatch=%lld",
		r.turn, r.ctr[kPlotCalls], r.ctr[kPlotMatched], plotMs, r.ctr[kPlotFallback], r.ctr[kPlotVerified], r.ctr[kPlotMismatch]);
}

int CurrentTurn() {
	if (!g_ppCurrentGame) return -1;
	const char* game = static_cast<const char*>(*g_ppCurrentGame);
	if (!game) return -1;
	return *reinterpret_cast<const volatile int*>(game + cps::kOffGameTurn);
}

// ---- 替换函数 ----
// 只在 0x9684a9 这一个调用点替换 `GetPurchasedPlots(cityPlots, &key, &vec)`。
// 经近端桩（mov r9, r15; jmp）到达：plot = OnPlotChanged 的 r15，即信号送来的 Plot*（0x9683f2 mov r15, rdx；
// 0x968422 判过非空；到 0x9684a9 之前 r15 不再被写，被调函数也保存它）。栈和其他寄存器与原调用完全一样，
// 所以这就是一个返回到 0x9684ae 的普通 x64 函数。
//
// GetPurchasedPlots（0xeb40..0xebf2）对 N = (uint32)[map+0x30]、map = [cityPlots+0x10] 做的是：
//     for i = N-1 down to 0:
//         a = map->vtbl[0x90](map, i)->vtbl[0x30](...)       GetPlotUnchecked, GetCityAttributes
//         if (int16)(int8)a[0x1c] == key.player && (int32)a[0xc] == key.id && key.type == 2: push i
//     return (vec.end - vec.begin) >> 2
// 调用方只问 GetIndex(plot) 在不在这个 vector 里（0x9684d1..0x968508），所以唯一可能起作用的元素是
// i = GetIndex(plot)：当且仅当 i < N（与循环一样按无符号比较）且地图第 i 格满足判定时它才在。我们压入的
// 正是它——同样的判定、同样的虚调用、同样的压入代码（快路径，否则 DoInsertValue 0x34df40），这样调用方
// 的释放（0x968532 -> 0x36e20）释放的就是游戏自己分配器给出的内存。
// 两个虚表槽必须是核对过的（纯读）函数；否则改为运行原版 GetPurchasedPlots（计入 plot_fallback）。
long long VecSize(const GameVec* v) { return (reinterpret_cast<const char*>(v->end) - reinterpret_cast<const char*>(v->begin)) >> 2; }

void PushLikeGetPurchasedPlots(GameVec* vec, int32_t index) {
	int32_t* e = vec->end;                       // 0xeba6..0xebbf
	if (e < vec->cap) {
		vec->end = e + 1;
		if (e) *e = index;
		return;
	}
	const int32_t value = index;                 // 0xebc1..0xebc9: DoInsertValue(vec, end, &i)
	g_doInsert(vec, e, &value);
}

void VerifyPlot(void* cityPlots, const PlotKey* key, int index, bool filteredHit, bool inRange) {
	GameVec full = {};
	g_gpp(cityPlots, key, &full);
	long long hits = 0;
	bool descending = true;
	for (const int32_t* p = full.begin; p != full.end; ++p) {
		if (*p == index) ++hits;
		if (p != full.begin && static_cast<uint32_t>(p[-1]) <= static_cast<uint32_t>(*p)) descending = false;
	}
	const long long size = VecSize(&full);
	if (full.begin)                              // 与调用方的释放完全一样（0x96851e..0x968532）
		g_vecFree(&full.alloc, full.begin,
				static_cast<size_t>(reinterpret_cast<char*>(full.cap) - reinterpret_cast<char*>(full.begin)) & ~size_t(3));
	g_stats.Count(cps::kPlotVerified, 1);
	if ((hits > 0) == filteredHit && hits <= 1 && descending) return;
	g_stats.Count(cps::kPlotMismatch, 1);
	if (InterlockedIncrement(&g_plotMismatchLogged) <= kMaxMismatchLines)
		Say("VerifyPlotChanged MISMATCH: plot index=%d (in range %d) key={player=%d type=%d id=%d} filtered=%d "
			"original: %lld hit(s), descending=%d, vector size %lld", index, inRange ? 1 : 0, key->player, key->type,
			key->id, filteredHit ? 1 : 0, hits, descending ? 1 : 0, size);
}

long long __fastcall Fast_GetPurchasedPlots(void* cityPlots, const void* keyp, void* vecp, const void* plot) {
	const unsigned long long t0 = __rdtsc();
	using namespace cps;
	GameVec* vec = static_cast<GameVec*>(vecp);
	const PlotKey* key = static_cast<const PlotKey*>(keyp);
	g_stats.Touch(CurrentTurn());
	char* map = *reinterpret_cast<char* const*>(static_cast<char*>(cityPlots) + kOffCityPlotsMap);
	void* const* mapVt = *reinterpret_cast<void* const* const*>(map);
	const void* getPlot = mapVt[kVtMapGetPlot / sizeof(void*)];
	long long result;
	if (getPlot != g_expGetPlot) {
		result = g_gpp(cityPlots, keyp, vecp);
		g_stats.Count(kPlotFallback, 1);
	} else {
		const uint32_t n = *reinterpret_cast<const uint32_t*>(map + kOffMapPlotCount);
		const int index = g_getIndex(plot);
		bool hit = false, fallback = false;
		const bool inRange = static_cast<uint32_t>(index) < n;
		if (inRange) {
			const void* q = reinterpret_cast<FnGetPlot>(const_cast<void*>(getPlot))(map, static_cast<unsigned>(index));
			void* const* plotVt = *reinterpret_cast<void* const* const*>(q);
			const void* getAttrs = plotVt[kVtPlotGetAttrs / sizeof(void*)];
			if (getAttrs != g_expGetAttrs) {
				fallback = true;
			} else {
				const char* a = reinterpret_cast<FnGetAttrs>(const_cast<void*>(getAttrs))(q);
				hit = static_cast<int16_t>(*reinterpret_cast<const int8_t*>(a + kOffAttrOwner)) == key->player &&
						*reinterpret_cast<const int32_t*>(a + kOffAttrCityId) == key->id && key->type == kKeyTypeCity;
			}
		}
		if (fallback) {
			result = g_gpp(cityPlots, keyp, vecp);
			g_stats.Count(kPlotFallback, 1);
		} else {
			if (hit) PushLikeGetPurchasedPlots(vec, index);
			result = VecSize(vec);
			if (g_plotVerifyLeft > 0 && InterlockedDecrement64(&g_plotVerifyLeft) >= 0)
				VerifyPlot(cityPlots, key, index, hit, inRange);
			if (hit) g_stats.Count(kPlotMatched, 1);
		}
	}
	g_stats.Count(kPlotCalls, 1);
	g_stats.Count(kPlotTicks, static_cast<long long>(__rdtsc() - t0));
	return result;
}

// 本模块自有的可执行内存，距 nearAddr ±2 GB 以内（rel32 call 必须够得着）。逐个区域遍历地址空间，
// 先向下再向上，取第一个空闲的分配粒度块。返回可读写；调用方写好桩后改成可执行只读。
unsigned char* AllocNear(const void* nearAddr, size_t size) {
	SYSTEM_INFO si;
	GetSystemInfo(&si);
	const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
	const uintptr_t minApp = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
	const uintptr_t maxApp = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
	const uintptr_t t = reinterpret_cast<uintptr_t>(nearAddr);
	const uintptr_t reach = 0x7FF00000;   // 比 2 GB 留一点余量给桩大小和 rel32 基点
	const uintptr_t lo = (t > reach + minApp) ? t - reach : minApp;
	const uintptr_t hi = (maxApp - t > reach) ? t + reach : maxApp;
	MEMORY_BASIC_INFORMATION mbi;
	for (uintptr_t a = (t / gran) * gran; a >= lo && a >= gran;) {
		if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi)) break;
		if (mbi.State == MEM_FREE) {
			void* p = VirtualAlloc(reinterpret_cast<void*>(a), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
			if (p) return static_cast<unsigned char*>(p);
		}
		const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.State == MEM_FREE ? mbi.BaseAddress : mbi.AllocationBase);
		if (base < gran) break;
		const uintptr_t next = ((base - 1) / gran) * gran;
		if (next >= a) break;
		a = next;
	}
	for (uintptr_t a = ((t + gran - 1) / gran) * gran; a <= hi;) {
		if (!VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi)) break;
		if (mbi.State == MEM_FREE) {
			void* p = VirtualAlloc(reinterpret_cast<void*>(a), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
			if (p) return static_cast<unsigned char*>(p);
		}
		const uintptr_t endR = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
		const uintptr_t next = ((endR + gran - 1) / gran) * gran;
		if (next <= a) break;
		a = next;
	}
	return nullptr;
}

bool FitsRel32(const unsigned char* from, const unsigned char* to) {
	const long long d = reinterpret_cast<long long>(to) - reinterpret_cast<long long>(from);
	return d >= INT32_MIN && d <= INT32_MAX;
}

// ---- 地址核对 ----
// 参考构建的原始 RVA（ResolveByRvaEx，不做矫正）。Loader 的 ResolveByRva 会把它们当成其符号库所属构建
// 的 RVA 再做映射；这里从不用它，因为下面的调用点本来就只属于这一个构建。
unsigned char* Raw(uintptr_t rva) { return static_cast<unsigned char*>(g_api->ResolveByRvaEx(kHookImageGameCoreXP2, rva, kSectionImage)); }

struct Checked {
	unsigned char* addr = nullptr;
	cps::Entry entry = cps::Entry::Mismatch;
	bool usable() const { return addr && entry != cps::Entry::Mismatch; }
};
Checked g_pro[cps::kPrologueCount];
std::string g_failed;   // 失败的核对项 id，写日志用

void Fail(const char* id) {
	if (!g_failed.empty()) g_failed += ",";
	g_failed += id;
}
void CheckPrologues() {
	for (int i = 0; i < cps::kPrologueCount; ++i) {
		const cps::Prologue& t = cps::kPrologues[i];
		Checked c;
		c.addr = Raw(t.rva);
		c.entry = cps::ClassifyEntry(c.addr, t.bytes, t.len);
		g_pro[i] = c;
		if (c.entry == cps::Entry::Mismatch) {
			Say("%s (rva 0x%llx): entry bytes do not match the reference build (at %p) / 入口字节与参考版本不符", t.label,
				static_cast<unsigned long long>(t.rva), static_cast<void*>(c.addr));
			Fail(t.id);
		} else if (c.entry == cps::Entry::HookedByOther) {
			Say("%s (rva 0x%llx): entry already hooked by another plugin (rest of the prologue matches) / 入口已被其他插件挂钩",
				t.label, static_cast<unsigned long long>(t.rva));
		}
	}
}
bool SiteOk(const char* id) {
	for (const cps::Site& s : cps::kSites) {
		if (strcmp(s.id, id) != 0) continue;
		const unsigned char* p = Raw(s.rva);
		if (p && memcmp(p, s.bytes, s.len) == 0) return true;
		Say("code check %s (rva 0x%llx) failed / 代码校验失败", id, static_cast<unsigned long long>(s.rva));
		Fail(id);
		return false;
	}
	Fail(id);
	return false;
}
// 指令里的 rel32 必须恰好指向预期的 RVA。
bool RelOk(const char* id) {
	for (const cps::Rel& r : cps::kRels) {
		if (strcmp(r.id, id) != 0) continue;
		const unsigned char* p = Raw(r.rva);
		const unsigned char* want = Raw(r.target);
		if (p && want) {
			int32_t disp = 0;
			memcpy(&disp, p + r.dispOff, sizeof disp);
			if (p + r.insnLen + disp == want) return true;
		}
		Say("rel32 check %s (rva 0x%llx -> 0x%llx) failed / 相对地址校验失败", id, static_cast<unsigned long long>(r.rva),
			static_cast<unsigned long long>(r.target));
		Fail(id);
		return false;
	}
	Fail(id);
	return false;
}
bool Usable(cps::PrologueId id) { return g_pro[id].usable(); }

// ---- 经 Loader 改写调用点 ----
// HookAPI::Patch(target, bytes, len) / Unpatch(target)：按 owner 保存被覆盖的字节；与别的补丁区间或已装钩子
// 的 32 字节前导窗口重叠时拒绝（InstallHook 也拒绝与已登记补丁重叠的序言）；页保护与指令缓存由 Loader 处理。
// 0x9684a9 距 OnPlotChanged 入口 0xc9 字节，不在入口钩子的 32 字节窗口内。5 字节 E8 只能够到 ±2 GB，所以要近端桩。
const char* InstallPlotPatch() {
	using namespace cps;
	if (!g_api->Patch || !g_api->Unpatch) return "the loader does not offer Patch/Unpatch";
	unsigned char* site = Raw(kRvaPlotCallSite);
	unsigned char* stub = AllocNear(site + kPlotCallLen, 4096);
	if (!stub) return "no free memory within 2 GB of the call site for the stub";
	if (!FitsRel32(site + kPlotCallLen, stub)) {
		VirtualFree(stub, 0, MEM_RELEASE);
		return "stub out of rel32 range";
	}
	memcpy(stub, kPlotStub, sizeof kPlotStub);
	const uintptr_t fn = reinterpret_cast<uintptr_t>(&Fast_GetPurchasedPlots);
	memcpy(stub + kPlotStubImm, &fn, sizeof fn);
	DWORD old = 0;
	if (!VirtualProtect(stub, 4096, PAGE_EXECUTE_READ, &old)) {
		VirtualFree(stub, 0, MEM_RELEASE);
		return "VirtualProtect(stub) failed";
	}
	FlushInstructionCache(GetCurrentProcess(), stub, sizeof kPlotStub);
	unsigned char call[kPlotCallLen] = { 0xE8 };
	const int32_t rel = static_cast<int32_t>(reinterpret_cast<intptr_t>(stub) - reinterpret_cast<intptr_t>(site + kPlotCallLen));
	memcpy(call + 1, &rel, sizeof rel);
	if (!g_api->Patch(site, call, sizeof call)) {
		VirtualFree(stub, 0, MEM_RELEASE);
		return "the loader refused the patch (another plugin patched or hooked this range; see Civ6DllLoader_Loader.log)";
	}
	if (memcmp(site, call, sizeof call) != 0) {   // Loader 说成功了，但字节不是我们写的
		if (g_api->Unpatch(site)) VirtualFree(stub, 0, MEM_RELEASE);   // 否则故意不释放桩
		return "patched bytes read back differently";
	}
	g_plotSite = site;
	g_plotStub = stub;
	g_plotPatched = true;
	return nullptr;
}

// 卸载时还原调用点并释放近端桩（与原插件相同）。Loader 不回滚补丁，而桩是本模块自己 VirtualAlloc 的内存：
// 不还原就只能每局泄漏一块。调用时 GameCore 仍映射、对局逻辑已停止。Loader 1.5.5 在 GameCore 卸载之后
// 才释放本插件（日志 "module queued for free after engine GameCore unload"），所以不还原也不会跳进已释放的代码；
// 还原既是为了不泄漏，也让正确性不依赖这个顺序。还原不成功时宁可把桩留在原地也不释放。
void RemovePlotPatch() {
	if (!g_plotPatched) return;
	g_plotPatched = false;
	const bool ok = g_api && g_api->Unpatch && g_api->Unpatch(g_plotSite);
	const bool restored = ok && memcmp(g_plotSite, cps::kSite_OpcCall, cps::kPlotCallLen) == 0;
	if (restored) {
		VirtualFree(g_plotStub, 0, MEM_RELEASE);
		Say("call site restored (Unpatch)");
	} else {
		// 桩留在原地：被改写的 call 可能仍会走到它（GameCore 马上就要卸载了）。
		Say("Unpatch %s - stub left in place / 调用点未能还原", ok ? "restored other bytes" : "failed");
	}
	g_plotSite = g_plotStub = nullptr;
}

void ResetState() {
	g_ppCurrentGame = nullptr;
	g_gpp = nullptr;
	g_getIndex = nullptr;
	g_doInsert = nullptr;
	g_vecFree = nullptr;
	g_expGetPlot = g_expGetAttrs = nullptr;
	g_plotSite = g_plotStub = nullptr;
	g_plotPatched = false;
	g_plotVerifyLeft = 0;
	g_plotMismatchLogged = 0;
	g_failed.clear();
	for (Checked& c : g_pro) c = Checked{};
}

// 返回 1 = 已打补丁，0 = 未生效（只有离线测试看它）。
int Install(HookAPI* api) {
	if (!api || !api->Log) return 0;
	g_api = api;
	ResetState();
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	g_stats.Init(&WriteTurnRow, freq.QuadPart);
	if (!g_api->ResolveByRvaEx || !g_api->IsImageLoaded) {
		Say("loader lacks ResolveByRvaEx/IsImageLoaded - module disabled");
		return 0;
	}
	if (!g_api->IsImageLoaded(kHookImageGameCoreXP2)) {
		Say("GameCore XP2 (Gathering Storm) is not the loaded ruleset - module inactive / 当前规则集不是风云变幻，本模块不工作");
		return 0;
	}

	// ---- 核对本修复依赖的一切 ----
	using namespace cps;
	CheckPrologues();
	// 每回合统计行的回合号：EndTurn 从 [ms_pkCurrentGame]+0xc0 打印 "Game Turn Ended: %i"。
	const bool turnOk = Usable(kP_EndTurn) && SiteOk("EndTurnGame") && RelOk("EndTurnGame") && SiteOk("EndTurnTurn");
	if (turnOk) g_ppCurrentGame = reinterpret_cast<void* const volatile*>(Raw(kRvaCurrentGame));
	else Say("turn number not confirmed from code - per-turn rows use turn=-1 and are written at unload / 回合号未确认");

	// 调用点周围的调用方（除去钩子可能覆盖的序言之外的整个函数体）、调用本身、GetPurchasedPlots 的函数体
	// （我们复现的判定），以及我们调用的、或论证需要其"纯读"性质的函数。短路求值：只记第一个失败项。
	const bool plotOk = Usable(kP_OnPlotChanged) && Usable(kP_GetPurchasedPlots) && Usable(kP_PlotGetIndex) && Usable(kP_EditMap) &&
			Usable(kP_GetPlotUnchecked) && Usable(kP_GetCityAttributes) && Usable(kP_CityAttrLookup) &&
			Usable(kP_DoInsertValue) && Usable(kP_VecFree) && Usable(kP_SetState) && SiteOk("OpcBody") &&
			SiteOk("OpcCall") && SiteOk("OpcTail") && SiteOk("GppBody") && RelOk("OpcCall") && RelOk("OpcGetIndex") &&
			RelOk("OpcSetState") && RelOk("OpcFree") && RelOk("GppInsert") && RelOk("IndexEditMap") &&
			RelOk("EditMapGame") && RelOk("AttrJmp") && RelOk("AttrCount") && RelOk("AttrData");
	if (plotOk) {
		g_gpp = reinterpret_cast<FnGetPurchasedPlots>(g_pro[kP_GetPurchasedPlots].addr);
		g_getIndex = reinterpret_cast<FnGetIndex>(g_pro[kP_PlotGetIndex].addr);
		g_doInsert = reinterpret_cast<FnDoInsert>(g_pro[kP_DoInsertValue].addr);
		g_vecFree = reinterpret_cast<FnVecFree>(g_pro[kP_VecFree].addr);
		g_expGetPlot = g_pro[kP_GetPlotUnchecked].addr;
		g_expGetAttrs = g_pro[kP_GetCityAttributes].addr;
		g_plotVerifyLeft = g_cfg.verifyPlotChanged;
	}

	// ---- 安装 ----
	std::string plotState;
	if (!plotOk) {
		plotState = "NOT ACTIVE (verification failed)";
		Say("未生效：地址校验失败 (%s)，可能是游戏版本不同 / NOT active: address verification failed (%s) - different game build?",
			g_failed.c_str(), g_failed.c_str());
	} else if (const char* why = InstallPlotPatch()) {
		plotState = std::string("NOT ACTIVE (") + why + ")";
		Say("未生效：无法修改调用点 0x9684a9（%s）。若其他插件修改了 OnPlotChanged (0x9683e0) 的这一段，请禁用其中一个。 / "
			"NOT active: cannot patch the call site 0x9684a9 (%s). If another plugin patches this part of OnPlotChanged "
			"(0x9683e0), disable one of them.", why, why);
	} else {
		char b[64];
		snprintf(b, sizeof b, "on (verify first %lld calls)", g_cfg.verifyPlotChanged);
		plotState = g_cfg.verifyPlotChanged ? b : "on";
	}
	Say("loaded: OnPlotChanged call site 0x9684a9 -> filtered GetPurchasedPlots: %s; turn numbers %s; one row per turn below",
		plotState.c_str(), turnOk ? "verified" : "unverified");
	return g_plotPatched ? 1 : 0;
}

}  // namespace

void CityPlotScan_Init(HookAPI* api) {
	(void)Install(api);
}

void CityPlotScan_Shutdown() {
	// 在 GameCore 仍映射时调用（Loader 的 UnloadDLL detour，在原函数之前）。调用点补丁由本模块还原。
	if (!g_api) return;
	RemovePlotPatch();
	g_stats.Flush();
	using namespace cps;
	if (g_cfg.verifyPlotChanged && g_gpp)
		Say("VerifyPlotChanged: %lld call(s) compared with the original GetPurchasedPlots, %lld mismatch(es) / 校验 %lld 次，不一致 %lld 次",
			g_stats.Total(kPlotVerified), g_stats.Total(kPlotMismatch), g_stats.Total(kPlotVerified), g_stats.Total(kPlotMismatch));
}
