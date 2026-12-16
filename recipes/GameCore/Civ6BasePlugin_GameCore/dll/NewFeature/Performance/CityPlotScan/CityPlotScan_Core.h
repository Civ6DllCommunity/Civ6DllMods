// CityPlotScan_Core.h —— 与游戏内存无关的部分：入口字节分类、每回合统计。离线测试原样使用。
//
// 移植自 github.com/bingyang1132/civ6-performance（MIT）plugins/GameCore/src/AggrCore.h；
// 删掉了 ini 解析、插件自带日志文件和巨作相关的计数，其余逻辑原样。
#pragma once
#include <cstdint>
#include <cstring>
#include <climits>
#include <intrin.h>

namespace cps {

// ---------------- 诊断参数 ----------------
// 本工程的模块是固定行为、没有运行时开关；这里等于原插件发行版 ini 的默认值，只在离线测试里改。
struct Config {
	long long verifyPlotChanged = 0;     // VerifyPlotChanged：前 N 次筛选调用额外跑一遍原函数比对
};

// ---------------- 入口字节 ----------------
enum class Entry { Match, HookedByOther, Mismatch };

// 入口跳转之后的字节：逐字节等于参考值；唯一例外是被跳转截断的那条指令的剩余部分可能被填成
// nop/int3（紧跟跳转之后、最多 10 字节的一段）。
inline bool TailMatches(const unsigned char* p, const unsigned char* want, size_t from, size_t len) {
	size_t i = from;
	while (i < len && i < from + 10 && p[i] != want[i] && (p[i] == 0x90 || p[i] == 0xCC)) ++i;
	return i < len && memcmp(p + i, want + i, len - i) == 0;
}

// Match：与参考序言相同。HookedByOther：开头被换成 MinHook 式跳转（E9 rel32，热补丁变体为 EB rel8），
// 跳转之后的字节仍然相符——说明函数没错，只是已经有人（经 Loader 的其他插件）挂了钩。
// 只用来确认"这是不是那个函数"；本模块不在这些入口上挂钩，所以别人挂钩不妨碍本模块。
inline Entry ClassifyEntry(const unsigned char* p, const unsigned char* want, size_t len) {
	if (!p) return Entry::Mismatch;
	if (memcmp(p, want, len) == 0) return Entry::Match;
	if (p[0] == 0xE9 && len > 5 && TailMatches(p, want, 5, len)) return Entry::HookedByOther;
	if (p[0] == 0xEB && len > 2 && TailMatches(p, want, 2, len)) return Entry::HookedByOther;
	return Entry::Mismatch;
}

// ---------------- 每回合统计 ----------------
// 每个游戏回合一行。某一回合的行在下一回合的第一个事件到来时写出，最后一行在卸载时写出。
//
// 地块路径是热路径（OnPlotChanged：每次地块事件、每个需求实例调一次，一次事件约 10^4 次），
// 所以计数加到分条计数器里（按线程 id 散列、每条占一个填充过的缓存行，原子加，不加锁），
// 只有读到的回合号与当前行不同时才拿锁（Touch）。Flush 把各条折叠并清零。与 Flush 赛跑的一次加法
// 会落到下一行：回合交界处的归属可能差一次调用，总数是准确的。
enum Ctr {
	kPlotCalls,       // 经过筛选的 GetPurchasedPlots 调用数（= 走到 0x9684a9 的 OnPlotChanged 次数）
	kPlotMatched,     // ……其中变化的地块属于本城（压入一个元素）
	kPlotTicks,       // 筛选路径内的 TSC 计数（含校验模式耗时）
	kPlotFallback,    // 虚表不是核对过的那张 -> 改为运行原版 GetPurchasedPlots
	kPlotVerified,    // 校验模式：与原函数比对过的调用数
	kPlotMismatch,    // 校验模式：成员或顺序不同（应为 0）
	kCtrCount
};

struct TurnRow {
	int turn = -1;
	long long ctr[kCtrCount] = {};
	bool any = false;
};

class TurnStats {
public:
	typedef void (*Sink)(const TurnRow& row, double plotMs);
	static const int kStripes = 16;
	void Init(Sink sink, long long qpcFreq) {
		InitializeSRWLock(&lock_);
		sink_ = sink;
		freq_ = qpcFreq > 0 ? qpcFreq : 1;
		row_ = TurnRow{};
		for (long long& v : total_) v = 0;
		for (Stripe& s : stripes_) for (volatile LONG64& v : s.v) v = 0;
		lastTurn_ = INT_MIN;
		LARGE_INTEGER q;
		QueryPerformanceCounter(&q);
		qpc0_ = q.QuadPart;
		tsc0_ = static_cast<long long>(__rdtsc());
		tscHz_ = 0.0;
	}

	// 热路径：每次调用 Touch(turn) 一次，然后每个计数器 Count() 一次。
	void Touch(int turn) {
		if (turn != lastTurn_) TouchSlow(turn);
	}
	void Count(Ctr c, long long n) {
		InterlockedExchangeAdd64(&stripes_[GetCurrentThreadId() & (kStripes - 1)].v[c], n);
	}
	void Flush() {
		AcquireSRWLockExclusive(&lock_);
		FlushLocked();
		ReleaseSRWLockExclusive(&lock_);
	}
	TurnRow Snapshot() {
		AcquireSRWLockShared(&lock_);
		TurnRow r = row_;
		ReleaseSRWLockShared(&lock_);
		return r;
	}
	// 尚未折叠的热路径计数（测试与卸载汇总用）。
	long long Pending(Ctr c) const {
		long long n = 0;
		for (const Stripe& s : stripes_) n += s.v[c];
		return n;
	}
	// 已写出各行的累计（卸载汇总用）。
	long long Total(Ctr c) const { return total_[c]; }
	double TscToMs(long long ticks) {
		if (tscHz_ <= 0.0) Calibrate();
		return tscHz_ > 0.0 ? static_cast<double>(ticks) * 1000.0 / tscHz_ : 0.0;
	}

private:
	// 每条 128 字节；>= 56 字节的间隔保证无论基址如何对齐，两条都不会落在同一个 64 字节缓存行上
	// （不用 alignas：它只会填充结构体，并在 /W4 下报警告）。
	struct Stripe {
		volatile LONG64 v[kCtrCount];
		char pad[128 - kCtrCount * sizeof(LONG64)];
	};

	void TouchSlow(int turn) {
		AcquireSRWLockExclusive(&lock_);
		if (row_.any && turn != row_.turn) FlushLocked();
		row_.turn = turn;
		row_.any = true;
		lastTurn_ = turn;
		ReleaseSRWLockExclusive(&lock_);
	}
	// 用 Init 时取的 QPC/TSC 对算 TSC 频率（至少间隔 10 ms；每次 Flush 重新校准）。
	void Calibrate() {
		LARGE_INTEGER q;
		QueryPerformanceCounter(&q);
		while (q.QuadPart - qpc0_ < freq_ / 100) {
			YieldProcessor();
			QueryPerformanceCounter(&q);
		}
		const long long dt = static_cast<long long>(__rdtsc()) - tsc0_;
		if (dt > 0) tscHz_ = static_cast<double>(dt) * static_cast<double>(freq_) / static_cast<double>(q.QuadPart - qpc0_);
	}
	void FlushLocked() {
		long long folded[kCtrCount] = {};
		bool anyCtr = false;
		for (Stripe& s : stripes_)
			for (int c = 0; c < kCtrCount; ++c) {
				const long long v = InterlockedExchange64(&s.v[c], 0);
				folded[c] += v;
				if (v) anyCtr = true;
			}
		for (int c = 0; c < kCtrCount; ++c) row_.ctr[c] += folded[c];
		if (!row_.any && !anyCtr) return;
		for (int c = 0; c < kCtrCount; ++c) total_[c] += row_.ctr[c];
		if (sink_) {
			const double plotMs = row_.ctr[kPlotTicks] ? (Calibrate(), TscToMs(row_.ctr[kPlotTicks])) : 0.0;
			sink_(row_, plotMs);
		}
		row_ = TurnRow{};
		lastTurn_ = INT_MIN;
	}
	SRWLOCK lock_ = SRWLOCK_INIT;
	Sink sink_ = nullptr;
	long long freq_ = 1;
	TurnRow row_;
	Stripe stripes_[kStripes] = {};
	long long total_[kCtrCount] = {};
	volatile int lastTurn_ = INT_MIN;
	long long qpc0_ = 0;
	long long tsc0_ = 0;
	double tscHz_ = 0.0;
};

}  // namespace cps
