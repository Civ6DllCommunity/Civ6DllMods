// SyncArchiveIndex.cpp —— FGameSyncManager 同步表的注册/注销提速（DX11 / DX12 两个 exe 都支持）。
//
// 问题：游戏创建的每个 FAutoArchive（单位、城市、玩家……以及每一个 GameEffects 修改器各一个）都要把
// 自己的 64 位 id 登记到 exe 里的 FGameSyncManager。登记表是 FGameSyncManager+0x10 处的
// eastl::hash_map<uint64_t, FAutoArchive*>，桶号 = id 低 32 位 % 桶数；而 GameCore 给修改器编的 id 是
// {player = -1, type = 0x45, instance}，instance 放在**高** 32 位，于是所有修改器挤进同一个桶。
// Register 每登记一个新 id 要把这条链走三遍（两次内联 find + DoInsertKey 查重），Unregister 走两遍
// （find + erase 找前驱）：一次读档或一个回合是 O(N²)，大型模组后期每次读档多花 35～60 秒、每回合多花数秒。
//
// 做法（按构造保证结果一致）：挂钩 Register（虚表槽 0）和 Unregister（槽 1）。表本身**完全不改**——
// 同样的桶函数、同样的节点、同样的链表顺序、同样参数同样顺序的分配器调用、同样的扩容决定——所以凡是读这张表
// 的代码（联机同步校验、快照都会遍历它）看到的都和原版一模一样。我们只在旁边维护 key -> {节点, 前驱} 的索引，
// 让查重和找前驱不必走链。原版只打一行日志就返回的情形（无 id、id 冲突、注销未知 archive）以及任何意外情况，
// 都交给原函数处理。与反汇编的逐条对应见 SyncArchiveIndex_Core.h。
//
// 安全：凡是我们复现其行为或直接调用的函数（Register、Unregister、Erase、DoInsertKey、operator[]、DoRehash、
// GetRehashRequired 及其素数表、分配器入口、确定布局的构造函数），每一段字节都做哈希，和离线分析过的 exe
// 比对（SyncArchiveIndex_Targets.h）；任何不同 -> 一个钩子都不装。运行期要求 manager 的虚表就是核对过的那张；
// 每次快速操作前都核对索引与表的桶数组 / 桶数 / 元素数，对不上就从表重建索引（表本身不一致则本次会话关闭快速
// 路径，之后每次调用都走原函数）。Audit 在每一波操作开始时全量比对表与索引；Verify=N 用原版遍历交叉核对前 N 次。
//
// 移植自 github.com/bingyang1132/civ6-performance（MIT）plugins/SyncFix/src/Civ6Perf_SyncFix.cpp（0.1.0）。
// 与原插件的差别：没有 ini（诊断参数取原发行版默认值，见 sf::Config）、不写独立日志文件（全部进 Loader 日志，
// 前缀 [SyncArchiveIndex]）、不在卸载时写"session total"（本工程 Global 插件没有 OnUnload）；
// 挂钩、核对、索引维护与降级逻辑逐行照搬。
#include "pch.h"
#include "HookAPI.h"
#include "SyncArchiveIndex.h"
#include "SyncArchiveIndex_Targets.h"
#include "SyncArchiveIndex_Core.h"
#include <process.h>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace {

typedef bool(__fastcall* FnRegister)(void* manager, void* archive);
typedef void(__fastcall* FnUnregister)(void* manager, void* archive);

// ---- 状态（Global 插件常驻进程，Init 必须幂等）----
HookAPI* g_api = nullptr;
sf::Config g_cfg;
FnRegister g_origRegister = nullptr;
FnUnregister g_origUnregister = nullptr;
sf::Helpers g_h;
const void* g_vtable = nullptr;          // base + 核对过的虚表 RVA
const sf::ExeTargets* g_targets = nullptr;
uintptr_t g_base = 0;
CRITICAL_SECTION g_cs;
bool g_csReady = false;
sf::Index g_index;
volatile LONG g_fast = 0;                // 1 = 快速路径生效
bool g_installed = false;
bool g_regHooked = false, g_unregHooked = false;
long long g_verifyLeft = 0;
long long g_mismatchLines = 0;
sf::Burst g_burst, g_total;
long long g_burstNo = 0;
long long g_qpcFreq = 1;
bool g_auditPending = false;
double g_nsPerStep = 0.0;                // 游戏内实测：原版走一步链的耗时（来自 audit）
HANDLE g_flushThread = nullptr;
bool g_testNoThread = false;             // 仅离线测试：不起后台刷新线程

void Say(const char* fmt, ...) {
	if (!g_api || !g_api->Log) return;
	char msg[1800];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	g_api->Log("[SyncArchiveIndex] %s", msg);
}

long long Qpc() {
	LARGE_INTEGER q;
	QueryPerformanceCounter(&q);
	return q.QuadPart;
}
double Ms(long long ticks) { return 1000.0 * static_cast<double>(ticks) / static_cast<double>(g_qpcFreq); }

void Disable(const char* why) {
	if (InterlockedExchange(&g_fast, 0) == 1)
		Say("fast path OFF for the rest of the session: %s - every call now runs the original / 快速路径已关闭：%s", why, why);
	g_index.Invalidate();
}

// ---- 每波统计（调用方持有 g_cs）----
void AddBurst(const sf::Burst& d) {
	sf::Burst* rows[2] = { &g_burst, &g_total };
	for (sf::Burst* r : rows) {
		r->regCalls += d.regCalls; r->regInserted += d.regInserted; r->regAlready += d.regAlready; r->regOriginal += d.regOriginal;
		r->unregCalls += d.unregCalls; r->unregErased += d.unregErased; r->unregOriginal += d.unregOriginal;
		r->rehashes += d.rehashes; r->rebuilds += d.rebuilds; r->verified += d.verified; r->mismatches += d.mismatches;
		r->insChainSum += d.insChainSum; r->delChainSum += d.delChainSum; r->delPosSum += d.delPosSum;
		r->delPosCount += d.delPosCount; r->ticks += d.ticks;
		if (!r->firstQpc) r->firstQpc = d.firstQpc;
		r->lastQpc = d.lastQpc;
		if (d.maxChainSeen > r->maxChainSeen) r->maxChainSeen = d.maxChainSeen;
	}
}

// 原插件这里是写进自带日志文件的一整行；进 Loader 日志后拆成两行，避免单行过长。字段与原插件相同。
void WriteBurstLine(const char* label, long long no, const sf::Burst& b) {
	uint32_t longest = 0, longestBucket = 0;
	size_t nonEmpty = 0;
	if (g_index.Valid()) g_index.ChainStats(&longest, &longestBucket, &nonEmpty);
	// 原版遍历量估算：插入 = 3 遍链（2 次 find + DoInsertKey），删除 = find + 找前驱，
	// 每遍约走到节点所在位置（平均半条链；Verify 模式下是精确值）
	const double delSteps = b.delPosCount ? 2.0 * static_cast<double>(b.delPosSum) * static_cast<double>(b.unregErased) /
					static_cast<double>(b.delPosCount)
			: static_cast<double>(b.delChainSum);
	const double steps = 3.0 * static_cast<double>(b.insChainSum) + delSteps;
	char est[96] = "n/a (no audit yet)";
	if (g_nsPerStep > 0.0) snprintf(est, sizeof est, "%.1f s at %.2f ns/step", steps * g_nsPerStep * 1e-9, g_nsPerStep);
	Say("%s %lld: %.1f s wall; register=%lld (inserted %lld, already registered %lld, original %lld) unregister=%lld "
		"(erased %lld, original %lld); table %u entries; longest chain now %u (bucket %u), %zu non-empty buckets, longest seen %u",
		label, no, Ms(b.lastQpc - b.firstQpc) / 1000.0, b.regCalls, b.regInserted, b.regAlready, b.regOriginal, b.unregCalls,
		b.unregErased, b.unregOriginal, g_index.Valid() ? static_cast<unsigned>(g_index.Size()) : 0u, longest, longestBucket,
		nonEmpty, b.maxChainSeen);
	Say("%s %lld: rehash %lld, index rebuild %lld, verified %lld, mismatch %lld; time in hooks %.1f ms; vanilla chain steps "
		"avoided ~%.3g -> ~%s",
		label, no, b.rehashes, b.rebuilds, b.verified, b.mismatches, Ms(b.ticks), steps, est);
}

void FlushBurstLocked() {
	if (!g_burst.Any()) return;
	WriteBurstLine("burst", ++g_burstNo, g_burst);
	g_burst = sf::Burst{};
	g_auditPending = g_cfg.audit;
}

unsigned __stdcall FlushThread(void*) {
	for (;;) {
		Sleep(500);
		if (!g_csReady) continue;
		EnterCriticalSection(&g_cs);
		if (g_burst.Any() && Ms(Qpc() - g_burst.lastQpc) >= static_cast<double>(g_cfg.burstGapMs)) FlushBurstLocked();
		LeaveCriticalSection(&g_cs);
	}
}

// ---- 索引维护（调用方持有 g_cs）----
bool EnsureIndex(sf::Table* t, sf::Burst* d) {
	if (g_index.Matches(t)) return true;
	const bool hadIndex = g_index.Valid();
	std::string why;
	if (!g_index.Rebuild(t, &why)) {
		Disable(("the game's table is not consistent: " + why).c_str());
		return false;
	}
	++d->rebuilds;
	if (hadIndex || g_total.regCalls + g_total.unregCalls > 0)
		Say("index rebuilt from the table (%u entries, %u buckets)%s", t->nElements, t->nBuckets,
			hadIndex ? " - the table changed outside our two hooks" : "");
	return true;
}

// 一波开始时的全量比对，顺带在游戏内实测原版走一步链的耗时（遍历最长链，只读）。
void RunAudit(sf::Table* t) {
	g_auditPending = false;
	if (!g_fast || !g_index.Valid()) return;
	const long long a0 = Qpc();
	std::string why;
	if (!g_index.Audit(t, &why)) {
		Say("AUDIT MISMATCH: %s", why.c_str());
		Disable("audit mismatch");
		return;
	}
	const long long a1 = Qpc();
	uint32_t longest = 0, lb = 0;
	size_t nonEmpty = 0;
	g_index.ChainStats(&longest, &lb, &nonEmpty);
	double ns = 0.0;
	if (longest >= 2000 && lb < t->nBuckets) {
		const long long w0 = Qpc();
		volatile uint64_t sink = 0;
		uint32_t n = 0;
		for (sf::Node* x = t->buckets[lb]; x; x = x->next, ++n) sink = sink + x->key;
		const long long w1 = Qpc();
		if (n) ns = 1e9 * static_cast<double>(w1 - w0) / static_cast<double>(g_qpcFreq) / n;
		if (ns > 0.0) g_nsPerStep = ns;
	}
	Say("audit ok: %u entries, %u buckets, longest chain %u (%.2f ns per vanilla chain step), audit %.1f ms", t->nElements,
		t->nBuckets, longest, ns, Ms(a1 - a0));
}

void BurstStart(long long now, sf::Table* t) {
	if (g_burst.Any() && Ms(now - g_burst.lastQpc) >= static_cast<double>(g_cfg.burstGapMs)) FlushBurstLocked();
	if (g_auditPending) RunAudit(t);
}

void Mismatch(const char* what, uint64_t key, sf::Burst* d) {
	++d->mismatches;
	if (++g_mismatchLines <= 20)
		Say("VERIFY MISMATCH (%s) id=0x%016llx", what, static_cast<unsigned long long>(key));
	Disable("verify mismatch");
}

// Verify：动手之前，索引给出的答案必须等于原版遍历该桶的结果（只读）。
bool VerifyBefore(sf::Table* t, uint64_t key, void* archive, bool isRegister, sf::Burst* d) {
	if (g_verifyLeft <= 0) return true;
	if (--g_verifyLeft == 0) Say("Verify: the configured number of operations has been checked (mismatches so far: %lld)",
			g_total.mismatches + d->mismatches);
	++d->verified;
	sf::Node* pred = nullptr;
	uint32_t pos = 0;
	sf::Node* v = sf::VanillaFind(t, key, &pred, &pos);
	const sf::Index::Entry* e = g_index.Find(key);
	if ((v != nullptr) != (e != nullptr) || (v && (e->node != v || e->prev != pred))) {
		Mismatch(isRegister ? "register lookup" : "unregister lookup", key, d);
		return false;
	}
	if (!isRegister && v && v->value == archive) {
		d->delPosSum += pos;
		++d->delPosCount;
	}
	return true;
}

bool VerifyAfterInsert(sf::Table* t, uint64_t key, uint32_t countBefore, sf::Burst* d) {
	const uint32_t b = static_cast<uint32_t>(key) % t->nBuckets;
	sf::Node* head = t->buckets[b];
	if (!head || head->key != key || t->nElements != countBefore + 1 || !g_index.Matches(t)) {
		Mismatch("after insert", key, d);
		return false;
	}
	return true;
}

// ---- detour ----
// bool FGameSyncManager::Register(FAutoArchive*) —— 虚表槽 0。调用方是 GameCore 的
// FAutoArchive::SetID / 读档（返回值存进 archive 的 +0x48 字节）。
bool __fastcall Detour_Register(void* manager, void* archive) {
	if (!g_fast || !archive || *static_cast<void* const*>(manager) != g_vtable) return g_origRegister(manager, archive);
	const uint64_t key = *reinterpret_cast<const uint64_t*>(static_cast<char*>(archive) + sf::kOffArchiveId);
	if (key == 0) return g_origRegister(manager, archive);   // 原版打 "without an ID" 日志并返回 0
	sf::Table* t = reinterpret_cast<sf::Table*>(static_cast<char*>(manager) + sf::kOffTableInManager);
	EnterCriticalSection(&g_cs);
	const long long t0 = Qpc();
	BurstStart(t0, t);
	sf::Burst d;
	d.regCalls = 1;
	bool ret = false, done = false;
	try {
		if (g_fast && EnsureIndex(t, &d) && VerifyBefore(t, key, archive, true, &d)) {
			const uint32_t countBefore = t->nElements;
			sf::OpInfo info;
			sf::Op op = g_index.Register(t, key, archive, g_h, &ret, &info);
			if (op == sf::Op::Inconsistent) {   // 重建一次再试
				std::string why;
				if (g_index.Rebuild(t, &why)) {
					++d.rebuilds;
					Say("index inconsistent at register id=0x%016llx - rebuilt", static_cast<unsigned long long>(key));
					info = sf::OpInfo{};
					op = g_index.Register(t, key, archive, g_h, &ret, &info);
				} else {
					Disable(("the game's table is not consistent: " + why).c_str());
				}
				if (op == sf::Op::Inconsistent) {
					Disable("index inconsistent after a rebuild");
					op = sf::Op::Slow;
				}
			}
			if (op == sf::Op::Done) {
				done = true;
				if (info.inserted) {
					++d.regInserted;
					d.insChainSum += info.chainBefore;
					if (info.chainBefore > d.maxChainSeen) d.maxChainSeen = info.chainBefore;
					if (info.rehashed) ++d.rehashes;
					if (!g_index.Valid()) Disable(("index lost after an insert: " + g_index.LastError()).c_str());
					else if (d.verified) VerifyAfterInsert(t, key, countBefore, &d);
				} else {
					++d.regAlready;
				}
			}
		}
	} catch (...) {
		// 只有索引自己的分配会抛异常。此时表是一致的：我们的写入要么还没开始，要么插入已经完整——那样下面的
		// 原函数会找到同一个 archive 的 id，不动表直接返回 1，和原版对同一 archive 第二次 Register 完全一样。
		Disable("out of memory in the side index");
	}
	if (!done) {
		ret = g_origRegister(manager, archive);
		++d.regOriginal;
		if (g_fast && !g_index.Matches(t)) {   // 原函数插入了（交给它的那些路径上它从不插入）
			try { EnsureIndex(t, &d); } catch (...) { Disable("out of memory in the side index"); }
		}
	}
	const long long t1 = Qpc();
	d.ticks = t1 - t0;
	d.firstQpc = t0;
	d.lastQpc = t1;
	AddBurst(d);
	LeaveCriticalSection(&g_cs);
	return ret;
}

// void FGameSyncManager::Unregister(FAutoArchive*) —— 虚表槽 1。调用方不看 rax。
void __fastcall Detour_Unregister(void* manager, void* archive) {
	if (!g_fast || !archive || *static_cast<void* const*>(manager) != g_vtable ||
			*(static_cast<const unsigned char*>(archive) + sf::kOffArchiveFlag) == 0) {
		g_origUnregister(manager, archive);   // 原版：空指针 / 未注册 -> 直接返回
		return;
	}
	const uint64_t key = *reinterpret_cast<const uint64_t*>(static_cast<char*>(archive) + sf::kOffArchiveId);
	if (key == 0) {
		g_origUnregister(manager, archive);   // 原版打 "without an ID" 日志
		return;
	}
	sf::Table* t = reinterpret_cast<sf::Table*>(static_cast<char*>(manager) + sf::kOffTableInManager);
	EnterCriticalSection(&g_cs);
	const long long t0 = Qpc();
	BurstStart(t0, t);
	sf::Burst d;
	d.unregCalls = 1;
	bool done = false;
	try {
		if (g_fast && EnsureIndex(t, &d) && VerifyBefore(t, key, archive, false, &d)) {
			sf::OpInfo info;
			sf::Op op = g_index.Unregister(t, key, archive, g_h, &info);
			if (op == sf::Op::Inconsistent) {
				std::string why;
				if (g_index.Rebuild(t, &why)) {
					++d.rebuilds;
					Say("index inconsistent at unregister id=0x%016llx - rebuilt", static_cast<unsigned long long>(key));
					info = sf::OpInfo{};
					op = g_index.Unregister(t, key, archive, g_h, &info);
				} else {
					Disable(("the game's table is not consistent: " + why).c_str());
				}
				if (op == sf::Op::Inconsistent) {
					Disable("index inconsistent after a rebuild");
					op = sf::Op::Slow;
				}
			}
			if (op == sf::Op::Done) {
				done = true;
				++d.unregErased;
				d.delChainSum += info.chainBefore;
				if (info.chainBefore > d.maxChainSeen) d.maxChainSeen = info.chainBefore;
			}
		}
	} catch (...) {
		Disable("out of memory in the side index");
	}
	if (!done) {
		g_origUnregister(manager, archive);
		++d.unregOriginal;
		if (g_fast && !g_index.Matches(t)) {
			try { EnsureIndex(t, &d); } catch (...) { Disable("out of memory in the side index"); }
		}
	}
	const long long t1 = Qpc();
	d.ticks = t1 - t0;
	d.firstQpc = t0;
	d.lastQpc = t1;
	AddBurst(d);
	LeaveCriticalSection(&g_cs);
}

// 每一段字节的哈希都必须等于离线分析时算出的值。
bool VerifyRanges(const sf::ExeTargets& tg, uintptr_t base, size_t imageSize, std::string* failed) {
	bool ok = true;
	for (int i = 0; i < sf::kRangeCount; ++i) {
		const sf::RangeRef& r = tg.r[i];
		if (static_cast<size_t>(r.rva) + r.len > imageSize) {
			*failed += std::string(failed->empty() ? "" : ", ") + r.name + " (outside the image)";
			ok = false;
			continue;
		}
		const unsigned char* p = reinterpret_cast<const unsigned char*>(base + r.rva);
		const uint64_t h = sf::Fnv1a64(p, r.len);
		if (h != r.fnv) {
			char b[200];
			snprintf(b, sizeof b, "%s 0x%x (hash %016llx, expected %016llx%s)", r.name, r.rva, static_cast<unsigned long long>(h),
					static_cast<unsigned long long>(r.fnv), p[0] == 0xE9 ? "; entry is a jump - another plugin hooks it" : "");
			*failed += std::string(failed->empty() ? "" : ", ") + b;
			ok = false;
		}
	}
	const uintptr_t* vt = reinterpret_cast<const uintptr_t*>(base + tg.vtable);
	if (static_cast<size_t>(tg.vtable) + 16 > imageSize || vt[0] != base + tg.r[sf::kR_Register].rva ||
			vt[1] != base + tg.r[sf::kR_Unregister].rva) {
		*failed += std::string(failed->empty() ? "" : ", ") + "FGameSyncManager vtable slots 0/1";
		ok = false;
	}
	return ok;
}

// 返回值同原插件 OnLoad：1 = 已处理（含"挂上了 Register 但快速路径未开"），0 = 未生效。只有离线测试看它。
int Install(HookAPI* api) {
	if (g_installed) {   // Global 插件常驻，第二次调用不能重复挂钩
		if (g_api) Say("Init called again - already installed, nothing to do");
		return 1;
	}
	if (!api || !api->Log || !api->InstallHook || !api->GetImageInfo) return 0;
	g_api = api;
	LARGE_INTEGER freq;
	QueryPerformanceFrequency(&freq);
	g_qpcFreq = freq.QuadPart > 0 ? freq.QuadPart : 1;

	const HookImageId image = HookCurrentExeImage(g_api);
	if (image == kHookImageExeDx12) g_targets = &sf::kTargetsDX12;
	else if (image == kHookImageExeDx11) g_targets = &sf::kTargetsDX11;
	else {
		Say("未识别的游戏程序（既不是 CivilizationVI_DX12.exe 也不是 CivilizationVI.exe），未挂钩 / unknown executable - nothing hooked");
		return 0;
	}
	HookImageInfo info{};
	info.structSize = sizeof(HookImageInfo);
	if (!g_api->GetImageInfo(image, &info) || !info.base) {
		Say("GetImageInfo failed - nothing hooked");
		return 0;
	}
	g_base = info.base;
	std::string failed;
	if (!VerifyRanges(*g_targets, info.base, info.imageSize, &failed)) {
		Say("未生效：%s 与分析过的版本不同（%s）。游戏更新了，或者另一个插件改了这些函数。什么都没有挂钩，游戏按原样运行。 / NOT active: %s "
			"differs from the analysed build (%s). Game updated, or another plugin modifies these functions. Nothing hooked.",
			g_targets->exe, failed.c_str(), g_targets->exe, failed.c_str());
		return 0;
	}
	const sf::RangeRef* r = g_targets->r;
	g_h.getRehash = reinterpret_cast<sf::FnGetRehash>(info.base + r[sf::kR_GetRehashRequired].rva);
	g_h.alloc = reinterpret_cast<sf::FnAlloc>(info.base + r[sf::kR_Alloc].rva);
	g_h.rehash = reinterpret_cast<sf::FnRehash>(info.base + r[sf::kR_DoRehash].rva);
	g_h.free = reinterpret_cast<sf::FnFree>(info.base + r[sf::kR_Free].rva);
	g_vtable = reinterpret_cast<const void*>(info.base + g_targets->vtable);
	if (!g_csReady) {
		InitializeCriticalSectionAndSpinCount(&g_cs, 4000);
		g_csReady = true;
	}
	g_verifyLeft = g_cfg.verify;
	g_auditPending = false;

	void* regAddr = reinterpret_cast<void*>(info.base + r[sf::kR_Register].rva);
	void* unregAddr = reinterpret_cast<void*>(info.base + r[sf::kR_Unregister].rva);
	g_regHooked = g_api->InstallHook(regAddr, reinterpret_cast<void*>(&Detour_Register), reinterpret_cast<void**>(&g_origRegister)) &&
			g_origRegister;
	if (g_regHooked)
		g_unregHooked = g_api->InstallHook(unregAddr, reinterpret_cast<void*>(&Detour_Unregister),
				reinterpret_cast<void**>(&g_origUnregister)) && g_origUnregister;
	g_installed = true;
	if (!g_regHooked || !g_unregHooked) {
		// 已装上的 detour 在 g_fast == 0 时把每次调用原样转给原函数。
		Say("未生效：加载器拒绝挂钩 %s（地址可能已被其他插件占用）；游戏按原样运行。 / NOT active: the loader refused to hook %s "
			"(address taken by another plugin?); the game runs unchanged.", !g_regHooked ? "Register" : "Unregister",
			!g_regHooked ? "Register" : "Unregister");
		return g_regHooked ? 1 : 0;
	}
	InterlockedExchange(&g_fast, 1);
	if (!g_testNoThread) {
		g_flushThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, &FlushThread, nullptr, 0, nullptr));
		if (g_flushThread) SetThreadPriority(g_flushThread, THREAD_PRIORITY_BELOW_NORMAL);
	}
	Say("active on %s: FGameSyncManager::Register 0x%x / Unregister 0x%x hooked, %d ranges verified; Verify=%lld Audit=%d / 已生效",
		g_targets->exe, r[sf::kR_Register].rva, r[sf::kR_Unregister].rva, static_cast<int>(sf::kRangeCount), g_cfg.verify,
		g_cfg.audit ? 1 : 0);
	return 1;
}

}  // namespace

void SyncArchiveIndex_Init(HookAPI* api) {
	(void)Install(api);
}
