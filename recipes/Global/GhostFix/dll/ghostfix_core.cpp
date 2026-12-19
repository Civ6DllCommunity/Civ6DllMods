// Host-side LAN disconnect repair. Only this module touches the EXE.
#include "ghostfix_core.h"
#include "ghostfix_exe_layout.h"

#include <cstdio>
#include <cstring>
#include <cstdint>

// Keep output in the Loader log, never create files in the mod directory.
static HookAPI* loader = nullptr;
static void gf_log(const char* fmt, ...) {
	if (!loader || !loader->IsDebugLogEnabled || !loader->IsDebugLogEnabled()) return;
	char message[1024]{};
	va_list args;
	va_start(args, fmt);
	vsnprintf_s(message, sizeof(message), _TRUNCATE, fmt, args);
	va_end(args);
	loader->Log("GhostFix: %s", message);
}

// ---------------------------------------------------------------------------
// hook 引擎全局
// ---------------------------------------------------------------------------
static volatile LONG g_callbacks = 0;
struct Arguments {
	uintptr_t rcx, rdx, r8, r9;
};
static GhostFixPlayerExistsFn g_player_exists = nullptr;
void ghostfix_set_player_exists(GhostFixPlayerExistsFn fn) {
	g_player_exists = fn;
}
static GhostFixPlayerScopeFn g_player_scope = nullptr;
void ghostfix_set_player_scope(GhostFixPlayerScopeFn fn) {
	g_player_scope = fn;
}
uintptr_t g_exe_base = 0; // exe 基址

static volatile uintptr_t g_session = 0;
static volatile LONG g_in_playerleft = 0;

// The Core may only clear m_bkicked for a recently marked player in this session.
// Eight independent slots allow late messages after consecutive kicks.

#define GF_KICK_SLOTS 8
static volatile LONG g_kick_pid[GF_KICK_SLOTS] = {-1, -1, -1, -1, -1, -1, -1, -1};
static volatile DWORD g_kick_ts[GF_KICK_SLOTS] = {0, 0, 0, 0, 0, 0, 0, 0};
static volatile LONG g_kick_rr = 0;
static DWORD g_kick_ctx_window_ms = 300000; // 5 分钟：覆盖 ENet 半开连接的超时/晚到确认
static ULONGLONG g_scan_deadline = 0;       // 扫描时限（GetTickCount64 基准），0 = 不限
static DWORD g_scan_budget_ms = 180000;     // 单次扫描时限（实测 60s 扫不完本机 ~7.5GB 私有内存）
static int g_scan_timeout = 0;              // 扫描是否因超时中断

// 待决修复：踢人时 S 还没定位到 ⇒ 记下 pid，等 S 从任何渠道（快路径/全扫描/hook 探针）拿到后补一次
// （g_in_playerleft 防重入：PlayerLeft 内部可能再经过踢人漏斗）
static volatile LONG g_fix_pending_pid = -1;
static volatile DWORD g_fix_pending_ts = 0;

// 同一玩家 1 秒内只修复一次（踢人链上有多个触发点：漏斗 / NetKicked / 入口）
static volatile LONG g_fix_last_pid = -1;
static volatile DWORD g_fix_last_ts = 0;

static volatile LONG g_funnel_pid = -1, g_net_pid = -1;
static volatile DWORD g_funnel_ts = 0, g_net_ts = 0;
static volatile LONG g_pl_req_pid = -1;
static volatile DWORD g_pl_req_ts = 0;

// Stop events and worker handles are per session. Never join from DllMain.

static HANDLE g_stop_event = nullptr;      // 手动重置事件：有信号 = 请求后台线程退出
static volatile LONG g_stop_requested = 0; // 供内存扫描循环无锁轮询
#define GF_MAX_THREADS 4
static HANDLE g_threads[GF_MAX_THREADS] = {};
static int g_thread_n = 0;
static volatile LONG g_live_threads = 0;
static volatile LONG g_installed = 0; // 1 = 处于安装态（install 幂等判据）
static const ghostfix_layout::Exe* g_exe_layout = nullptr;

static HookImageInfo exe_image{};
static uintptr_t bind_exe(HookAPI* api) {
	if (g_installed || g_callbacks || g_thread_n || ghostfix_live_patches()) return 0;
	g_exe_layout = nullptr;
	const auto id = HookCurrentExeImage(api);
	HookImageInfo info{sizeof(info), id};
	if (id == kHookImageInvalid || !api->GetImageInfo(id, &info) || info.image != id || !info.base) return 0;
	static ghostfix_layout::Exe resolved{};
	if (!ghostfix_layout::resolve(api, info, resolved)) return 0;
	exe_image = info;
	g_exe_layout = &resolved;
	loader = api;
	return info.base;
}

struct GfThreadScope {
	GfThreadScope() { InterlockedIncrement(&g_live_threads); }
	~GfThreadScope() { InterlockedDecrement(&g_live_threads); }
};

// 只发停止请求（不等待）：DllMain 进程退出路径专用
void ghostfix_request_stop(void) {
	InterlockedExchange(&g_stop_requested, 1);
	if (g_stop_event) SetEvent(g_stop_event);
}

// 可中断等待：返回 true = 收到停止请求
// （g_stop_event 未建时退化为 Sleep + 标志轮询，保证任何路径都能退出）
static bool gf_wait_stop(DWORD ms) {
	if (g_stop_event) return WaitForSingleObject(g_stop_event, ms) == WAIT_OBJECT_0;
	Sleep(ms);
	return g_stop_requested != 0;
}

// 启动后台线程：句柄登记进 g_threads[]（uninstall 统一管理，不再泄漏）
static HANDLE gf_start_thread(LPTHREAD_START_ROUTINE fn, const char* what) {
	if (g_thread_n >= GF_MAX_THREADS) {
		gf_log("ghostfix: %s 线程表已满(%d)，跳过启动", what, GF_MAX_THREADS);
		return nullptr;
	}
	HANDLE h = CreateThread(nullptr, 0, fn, nullptr, 0, nullptr);
	if (!h) {
		gf_log("ghostfix: %s CreateThread 失败 (err=%lu)", what, GetLastError());
		return nullptr;
	}
	g_threads[g_thread_n++] = h; // 句柄交给 gf_stop_threads 关闭，这里不 CloseHandle
	gf_log("ghostfix: %s thread started=%p (table=%d)", what, (void*)h, g_thread_n);
	return h;
}

// 停线程：置停止事件 → 逐句柄有界等待 → CloseHandle；返回“未按期退出”的线程数
static int gf_stop_threads(DWORD per_thread_ms) {
	ghostfix_request_stop();
	if (g_thread_n <= 0) {
		if (g_stop_event) {
			CloseHandle(g_stop_event);
			g_stop_event = nullptr;
		}
		return 0;
	}
	const DWORD t0 = GetTickCount();
	int stuck = 0;
	int retained = 0;
	for (int i = 0; i < g_thread_n; ++i) {
		HANDLE h = g_threads[i];
		g_threads[i] = nullptr;
		if (!h) continue;
		const DWORD r = WaitForSingleObject(h, per_thread_ms);
		if (r != WAIT_OBJECT_0) {
			++stuck;
			g_threads[retained++] = h;
			gf_log("ghostfix: thread %p 在 %u ms 内未退出（live=%ld）", (void*)h, per_thread_ms,
			       g_live_threads);
		} else {
			CloseHandle(h);
		}
	}
	g_thread_n = retained;
	if (!retained && g_stop_event) {
		CloseHandle(g_stop_event);
		g_stop_event = nullptr;
	}
	gf_log("ghostfix: 线程停止完成 stuck=%d live=%ld 用时 %u ms", stuck, g_live_threads,
	       static_cast<unsigned>(GetTickCount() - t0));
	return stuck;
}

// 标记"这台机器刚对某玩家执行了踢人"，开一个时间窗供 PCC 处理回调改写 m_bkicked。
static void gf_mark_kick_at(int playerID, DWORD now, const char* src_tag) {
	if (playerID <= 0 || playerID >= 64) return;
	int slot = -1;
	for (int i = 0; i < GF_KICK_SLOTS; ++i) {
		if (g_kick_pid[i] == playerID) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		slot = static_cast<int>((static_cast<DWORD>(InterlockedIncrement(&g_kick_rr)) - 1u) % GF_KICK_SLOTS);
		g_kick_pid[slot] = playerID;
	}
	g_kick_ts[slot] = now;
	gf_log("kick-ctx[%s]: 记录踢人 player=%d（槽 %d，窗口 %u ms，此后其 PCC 的 m_bkicked 强制 0）", src_tag,
	       playerID, slot, static_cast<unsigned>(g_kick_ctx_window_ms));
}

static void gf_mark_kick(int playerID, const char* src_tag) {
	gf_mark_kick_at(playerID, GetTickCount(), src_tag);
}

// 该玩家是否仍在某个踢人窗口内？命中时输出"踢人后多少 ms"。
static int gf_kick_marked_at(int playerID, DWORD now, DWORD* out_dt) {
	for (int i = 0; i < GF_KICK_SLOTS; ++i) {
		if (g_kick_pid[i] != static_cast<LONG>(playerID)) continue;
		const DWORD dt = now - g_kick_ts[i];
		if (dt < g_kick_ctx_window_ms) {
			if (out_dt) *out_dt = dt;
			return 1;
		}
	}
	return 0;
}

bool ghostfix_kick_marked(int playerId) {
	return !ghostfix_stop_requested() && playerId >= 0 && playerId < 64 &&
	       gf_kick_marked_at(playerId, GetTickCount(), nullptr) != 0;
}

// SEH 过滤器：记录异常码与故障地址（崩溃后可直接换算 RVA）

static int gf_exc_code = 0;
static uintptr_t gf_exc_addr = 0;
static int gf_exc_filter(LPEXCEPTION_POINTERS ep) {
	gf_exc_code = static_cast<int>(ep->ExceptionRecord->ExceptionCode);
	gf_exc_addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
	return EXCEPTION_EXECUTE_HANDLER;
}

// ---------------------------------------------------------------------------
// 在进程已提交内存里找 *(qword)==want 的对象（session 对象的 vtable 唯一 ⇒ 可靠定位）
// 每次新局主动丢弃旧会话。仅在快速定位失败后，由后台线程扫描。

// ---------------------------------------------------------------------------
static uintptr_t g_reg_base[32768];
static uintptr_t g_reg_size[32768];
static int g_reg_count = 0;

// 收集"私有 + 已提交 + 可读 + 非 guard"区域（游戏的大对象堆在高地址区）
static void gf_collect_regions(void) {
	g_reg_count = 0;
	SYSTEM_INFO si = {};
	GetSystemInfo(&si);
	uintptr_t addr = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
	const uintptr_t stop = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
	MEMORY_BASIC_INFORMATION mbi = {};
	while (!g_stop_requested && addr < stop && g_reg_count < 32768) {
		if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
		const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
		const uintptr_t size = static_cast<uintptr_t>(mbi.RegionSize);
		if (base + size <= addr) break;
		const DWORD prot = mbi.Protect;
		const bool readable =
		    (mbi.State == MEM_COMMIT) && (mbi.Type == MEM_PRIVATE) &&
		    (prot & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
		             PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) != 0 &&
		    (prot & (PAGE_GUARD | PAGE_NOACCESS)) == 0;
		if (readable && size <= 0x40000000) {
			g_reg_base[g_reg_count] = base;
			g_reg_size[g_reg_count] = size;
			++g_reg_count;
		}
		addr = base + size;
	}
}

// 扫描（**从高地址往低地址**：实测 session 对象落在 6.5-7.7 GB 区）：
//   逐区域整块 qword 比较，每扫过 1 GB 打一条进度日志；超时即中断并置 g_scan_timeout。
static int gf_scan_vtable(uintptr_t want, uintptr_t* out, int cap) {
	int found = 0;
	uintptr_t scanned = 0;
	uintptr_t next_log = 0x40000000;
	const DWORD t0 = GetTickCount();
	gf_collect_regions();
	gf_log("scan: %d 个私有可读区域，从高到低扫（上限 %u ms）", g_reg_count,
	       static_cast<unsigned>(g_scan_budget_ms));
	for (int i = g_reg_count - 1; i >= 0; --i) {
		const uintptr_t base = g_reg_base[i];
		const uintptr_t size = g_reg_size[i];
		__try {
			const uintptr_t* p = reinterpret_cast<const uintptr_t*>(base);
			const uintptr_t n = size / sizeof(uintptr_t);
			for (uintptr_t k = 0; k < n; ++k) {

				if ((k & 0xFFFFF) == 0 && g_stop_requested) {
					g_scan_timeout = 2;
					break;
				}
				if (p[k] == want) {
					if (out && found < cap) out[found] = base + k * sizeof(uintptr_t);
					++found;
					if (out && found >= cap) break;
				}
			}
		} __except (EXCEPTION_EXECUTE_HANDLER) {
		}
		scanned += size;
		if (g_scan_timeout == 2 || (out && found >= cap)) break;
		if (scanned >= next_log) {
			gf_log("scan: 已扫 %llu MB，命中 %d，用时 %u ms", static_cast<unsigned long long>(scanned >> 20),
			       found, static_cast<unsigned>(GetTickCount() - t0));
			next_log += 0x40000000;
		}
		if (g_scan_deadline && GetTickCount64() > g_scan_deadline) {
			g_scan_timeout = 1;
			break;
		}
	}
	gf_log("scan: 结束，共扫 %llu MB，命中 %d%s", static_cast<unsigned long long>(scanned >> 20), found,
	       g_scan_timeout == 2 ? "(停止请求中断)" : (g_scan_timeout ? "(超时中断)" : ""));
	return found;
}

// 扫描 + 校验：真 session 的 [+8] 指向 exe 模块内的内层 session 对象；
// 假阳性（例如恰好等于 vtable 值的字符串数据）通不过这一关。
static uintptr_t gf_find_session(int* hits_out) {
	uintptr_t cand[16] = {};
	g_scan_timeout = 0;
	g_scan_deadline = GetTickCount64() + g_scan_budget_ms;
	const int n = gf_scan_vtable(g_exe_base + g_exe_layout->session_vtable, cand, 16);
	g_scan_deadline = 0;
	if (hits_out) *hits_out = n;

	uintptr_t inner = 0;
	__try {
		const uintptr_t a = *reinterpret_cast<uintptr_t*>(g_exe_base + g_exe_layout->network_global);
		if (a) inner = *reinterpret_cast<uintptr_t*>(a + 8);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		inner = 0;
	}
	gf_log("fix: 期望 [S+8]=[A+8]=%p", (void*)inner);
	if (!inner) return 0;
	for (int i = 0; i < n && i < 16; ++i) {
		uintptr_t i8 = 0, vt8 = 0;
		__try {
			i8 = *reinterpret_cast<uintptr_t*>(cand[i] + 8);
			if (i8 > 0x10000) vt8 = *reinterpret_cast<uintptr_t*>(i8);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt8 = 0;
		}
		// 校验：[cand+8] 指向的对象其 vtable 落在 exe 镜像内（真 S 的内层对象是 exe 类）
		const bool inner_ok = ghostfix_target::accessible(exe_image, vt8, sizeof(uintptr_t), false);
		const bool match_b = (i8 != 0) && (i8 == inner);
		gf_log("fix: cand[%d]=%p [cand+8]=%p vt(+8)=%p %s%s", i, (void*)cand[i], (void*)i8, (void*)vt8,
		       inner_ok ? "OK" : "reject", match_b ? " MATCH-B" : "");
		if (match_b && inner_ok) return cand[i];
	}
	return 0;
}

static void gf_apply_session_fix(int playerID, const char* src);
static void gf_try_pending_fix(const char* src);

// 后台 session 定位线程（本局握手后启动）：
//   内存扫描可能持续数十秒，必须离开 hook 线程；命中后仅在本局缓存 g_session，踢人路径直接使用。

//   只读 A/B 的前 0x800 字节字段，瞬间完成；命中后无需全内存扫描。
static uintptr_t gf_find_session_via_net(void) {
	if (!g_exe_base) return 0;
	uintptr_t a = 0, b = 0;
	__try {
		a = *reinterpret_cast<uintptr_t*>(g_exe_base + g_exe_layout->network_global);
		if (a) b = *reinterpret_cast<uintptr_t*>(a + 8);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		a = 0;
		b = 0;
	}
	if (!a) return 0;
	const uintptr_t want = g_exe_base + g_exe_layout->session_vtable;
	const uintptr_t bases[2] = {a, b};
	for (int k = 0; k < 2; ++k) {
		const uintptr_t base = bases[k];
		if (!base) continue;
		for (unsigned off = 0; off < 0x800; off += 8) {
			uintptr_t v = 0, vt = 0, i8 = 0, vt8 = 0;
			__try {
				v = *reinterpret_cast<uintptr_t*>(base + off);
				if (v > 0x10000) vt = *reinterpret_cast<uintptr_t*>(v);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				continue;
			}
			if (vt != want) continue;
			__try {
				i8 = *reinterpret_cast<uintptr_t*>(v + 8);
				if (i8 > 0x10000) vt8 = *reinterpret_cast<uintptr_t*>(i8);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				vt8 = 0;
			}
			if (i8 == b && ghostfix_target::accessible(exe_image, vt8, sizeof(uintptr_t), false)) {
				gf_log("session: 快路径命中 S=%p (base=%p off=0x%X [S+8]=%p)", (void*)v, (void*)base, off,
				       (void*)i8);
				return v;
			}
			gf_log("session: 快路径候选 base=%p off=0x%X v=%p [v+8]=%p vt=%p 不合格", (void*)base, off,
			       (void*)v, (void*)i8, (void*)vt8);
		}
	}
	return 0;
}

static void gf_player_left_native(int playerID, const char* src);
static void gf_player_left_native_scoped(int playerID, const char* src);
struct GfAction {
	int player;
	const char* source;
};
static void gf_run_native_leave(void* context) {
	const auto* a = static_cast<GfAction*>(context);
	if (!ghostfix_stop_requested()) gf_player_left_native_scoped(a->player, a->source);
}

static DWORD WINAPI gf_player_left_thread(LPVOID) {
	GfThreadScope _scope;
	for (;;) {
		if (gf_wait_stop(100)) break;
		const int pid = static_cast<int>(g_pl_req_pid);
		if (pid < 0) continue;
		if (GetTickCount() - g_pl_req_ts < 300) continue;
		g_pl_req_pid = -1;
		gf_player_left_native(pid, "native");
	}
	gf_log("emu: player-left thread 退出（停止请求）");
	return 0;
}

// 将 SEH 保护的会话查询与外层线程计数的 RAII 作用域分开。
static DWORD WINAPI gf_session_thread_body() {
	gf_log("session: locator thread start (budget=%u ms)", static_cast<unsigned>(g_scan_budget_ms));
	for (int round = 1; round <= 6; ++round) {
		if (g_stop_requested) {
			gf_log("session: 收到停止请求，退出定位线程");
			return 0;
		}
		// Scanning is only a fallback for an unresolved kick. Ordinary matches
		// rely on Loader callbacks and the network manager.
		while (g_fix_pending_pid < 0) {
			if (gf_wait_stop(500)) return 0;
		}
		const uintptr_t s = g_session;
		uintptr_t vt = 0;
		if (s) {
			__try {
				vt = *reinterpret_cast<uintptr_t*>(s);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				vt = 0;
			}
		}
		if (s && vt == (g_exe_base + g_exe_layout->session_vtable)) {
			gf_log("session: 已就绪 S=%p (round %d)", (void*)s, round);
			gf_try_pending_fix("pending-captured");
			return 0;
		}
		const uintptr_t fast = gf_find_session_via_net();
		if (fast) {
			g_session = fast;
			gf_log("session: 快路径定位成功 S=%p（第 %d 轮）", (void*)fast, round);
			gf_try_pending_fix("pending-fast");
			return 0;
		}
		const DWORD t0 = GetTickCount();
		int hits = 0;
		const uintptr_t found = gf_find_session(&hits);
		if (found) {
			g_session = found;
			gf_log("session: 定位成功 S=%p（第 %d 轮，用时 %u ms）", (void*)found, round,
			       static_cast<unsigned>(GetTickCount() - t0));
			gf_try_pending_fix("pending-scan");
			return 0;
		}
		gf_log("session: 第 %d 轮未定位到（命中 %d），30 秒后重试", round, hits);

		if (gf_wait_stop(30000)) {
			gf_log("session: 收到停止请求，退出定位线程");
			return 0;
		}
	}
	gf_log("session: 放弃定位（已达最大轮次）");
	return 0;
}

static DWORD WINAPI gf_session_thread(LPVOID) {
	GfThreadScope _scope;
	const DWORD r = gf_session_thread_body();
	gf_log("session: locator thread 退出");
	return r;
}

// The player table starts at config + 0x2E0. Each slot uses 0x40 bytes.

static uintptr_t gf_app_player_entry(int playerID) {
	uintptr_t entry = 0;
	if (!g_exe_base || playerID < 0 || playerID >= 64) return 0;
	__try {
		typedef uintptr_t(__fastcall * CfgFn)(void);
		const CfgFn cfg = reinterpret_cast<CfgFn>(g_exe_base + g_exe_layout->config);
		const uintptr_t c = cfg();
		if (c) {
			const uintptr_t base = *reinterpret_cast<uintptr_t*>(c + 0x2E0);
			if (base) entry = base + static_cast<uintptr_t>(playerID) * 0x40;
		}
	} __except (gf_exc_filter(GetExceptionInformation())) {
		entry = 0;
	}
	return entry;
}

static int gf_app_slot_status(uintptr_t entry) {
	int st = -1;
	if (!g_exe_base || !entry) return -1;
	__try {
		typedef int(__fastcall * GetStatusFn)(void*);
		const GetStatusFn f = reinterpret_cast<GetStatusFn>(g_exe_base + g_exe_layout->get_status);
		st = f(reinterpret_cast<void*>(entry));
	} __except (gf_exc_filter(GetExceptionInformation())) {
		st = -1;
	}
	return st;
}

static void gf_app_set_slot_status(uintptr_t entry, int value) {
	if (!g_exe_base || !entry) return;
	__try {
		typedef void(__fastcall * SetStatusFn)(void*, int);
		const SetStatusFn f = reinterpret_cast<SetStatusFn>(g_exe_base + g_exe_layout->set_status);
		f(reinterpret_cast<void*>(entry), value);
	} __except (gf_exc_filter(GetExceptionInformation())) {
		gf_log("ai: SetSlotStatus 抛异常 code=0x%08X addr=%p", gf_exc_code, (void*)gf_exc_addr);
	}
}

// 入队：由后台线程延迟 ~300 ms 执行（不在引擎踢人调用栈内重入引擎）
static void gf_session_closed(int playerID, const char* src) {
	if (playerID < 0 || playerID >= 64) return;
	g_pl_req_pid = playerID;
	g_pl_req_ts = GetTickCount();
	gf_log("emu[%s]: 已排入原生玩家离开处理队列 (player=%d, 300ms 后执行)", src, playerID);
}

static void gf_player_left_native(int playerID, const char* src) {
	GfAction a{playerID, src};
	if (!ghostfix_stop_requested() && g_player_scope) g_player_scope(playerID, &gf_run_native_leave, &a);
}
static void gf_player_left_native_scoped(int playerID, const char* src) {
	if (!g_exe_base || playerID < 0 || playerID >= 64) return;

	uintptr_t b = 0, vtb = 0;
	__try {
		const uintptr_t a = *reinterpret_cast<uintptr_t*>(g_exe_base + g_exe_layout->network_global);
		if (a) b = *reinterpret_cast<uintptr_t*>(a + 8);
		if (b) vtb = *reinterpret_cast<uintptr_t*>(b);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		b = 0;
		vtb = 0;
	}
	if (!b) {
		gf_log("emu[%s]: 无内层 session B（A 链未就绪），跳过 (player=%d)", src, playerID);
		return;
	}
	if (!ghostfix_target::accessible(exe_image, vtb, 0x278, false)) {
		gf_log("emu[%s]: B vtable 不在 exe 镜像内 (%p)，跳过 (player=%d)", src, (void*)vtb, playerID);
		return;
	}
	uintptr_t x = 0;
	__try {
		typedef uintptr_t(__fastcall * Slot270Fn)(void*);
		const Slot270Fn slot = reinterpret_cast<Slot270Fn>(*reinterpret_cast<uintptr_t*>(vtb + 0x270));
		if (!ghostfix_target::accessible(exe_image, reinterpret_cast<uintptr_t>(slot), 1, true)) return;
		x = slot(reinterpret_cast<void*>(b));
	} __except (gf_exc_filter(GetExceptionInformation())) {
		x = 0;
	}
	if (!x) {
		gf_log("emu[%s]: X=B->vtable[0x270] 解析失败，跳过 (player=%d)", src, playerID);
		return;
	}
	typedef void(__fastcall * PlayerLeftNativeFn)(void*, int);
	const PlayerLeftNativeFn f = reinterpret_cast<PlayerLeftNativeFn>(g_exe_base + g_exe_layout->native_left);
	gf_log("emu[%s]: 调用原生玩家离开处理 (X=%p B=%p vt=%p player=%d)", src, (void*)x, (void*)b, (void*)vtb,
	       playerID);
	__try {
		f(reinterpret_cast<void*>(x), playerID);
		gf_log("emu[%s]: NativeLeave 正常返回 (player=%d)", src, playerID);
	} __except (gf_exc_filter(GetExceptionInformation())) {
		const uintptr_t rva =
		    (ghostfix_target::inside(exe_image, gf_exc_addr, 1)) ? (gf_exc_addr - g_exe_base) : 0;
		gf_log("emu[%s]: NativeLeave 抛异常 (player=%d) code=0x%08X addr=%p exe_rva=0x%llX", src, playerID,
		       gf_exc_code, (void*)gf_exc_addr, (unsigned long long)rva);
	}

	uintptr_t rec = 0;
	__try {
		typedef uintptr_t(__fastcall * RecFn)(void*, int);
		const RecFn rf = reinterpret_cast<RecFn>(g_exe_base + g_exe_layout->player_record);
		rec = rf(reinterpret_cast<void*>(x), playerID);
	} __except (gf_exc_filter(GetExceptionInformation())) {
		rec = 0;
	}
	gf_log("nl2[%s]: rec=(X=%p player=%d)=%p", src, (void*)x, playerID, (void*)rec);
	if (!rec) return;
	__try {
		typedef void(__fastcall * LeftFn)(void*, void*);
		const LeftFn lf = reinterpret_cast<LeftFn>(*reinterpret_cast<uintptr_t*>(vtb + 0x108));
		if (!ghostfix_target::accessible(exe_image, reinterpret_cast<uintptr_t>(lf), 1, true)) return;
		gf_log("nl2[%s]: 调用 session vtable[0x108](B=%p rec=%p) player=%d", src, (void*)b, (void*)rec,
		       playerID);
		lf(reinterpret_cast<void*>(b), reinterpret_cast<void*>(rec));
		gf_log("nl2[%s]: session vtable[0x108] 正常返回 (player=%d)", src, playerID);
	} __except (gf_exc_filter(GetExceptionInformation())) {
		gf_log("nl2[%s]: session vtable[0x108] 抛异常 (player=%d) code=0x%08X", src, playerID, gf_exc_code);
	}
}

static void gf_app_ai_takeover(int playerID, const char* src) {
	if (playerID < 0 || playerID >= 64) return;
	const uintptr_t entry = gf_app_player_entry(playerID);
	if (!entry) {
		gf_log("ai[%s]: entry 解析失败 (player=%d)", src, playerID);
		return;
	}
	const int st0 = gf_app_slot_status(entry);
	gf_log("ai[%s]: entry=%p 槽位状态=%d (player=%d)", src, (void*)entry, st0, playerID);
	if (st0 < 0) return;
	if (st0 == 1) {
		gf_log("ai[%s]: 已是 AI 槽，无需改动 (player=%d)", src, playerID);
		return;
	}
	gf_app_set_slot_status(entry, 1);
	const int st1 = gf_app_slot_status(entry);
	gf_log("ai[%s]: SetSlotStatus(%d -> 1 SS_COMPUTER) 完成，回读=%d", src, st0, st1);
}

// PlayerLeft(..., 1) updates the native session. The companion plugin
// corrects the corresponding PCC flag only for a marked player.

// These three interior branches are needed only during a forced native
// departure. Keep the original path for ordinary disconnects and other matches.
// g_in_playerleft serializes the override. No branch is changed on teardown.
static void* branch_edits[3]{};
static void restore_branches() {
	for (int i = 2; i >= 0; --i) {
		if (!branch_edits[i]) continue;
		if (loader->Unpatch(branch_edits[i])) {
			branch_edits[i] = nullptr;
		} else {
			loader->Log("GhostFix: branch restore refused, stopping repairs");
			ghostfix_request_stop();
		}
	}
}
static bool override_branches() {
	const auto& a = *g_exe_layout;
	const uintptr_t sites[]{a.closing_patch, a.mode_patch, a.send_patch};
	static constexpr uint8_t expected[][6] = {
	    {0x0f, 0x84, 0x2a, 2, 0, 0}, {0x0f, 0x84, 0x87, 0, 0, 0}, {0x0f, 0x84, 0xdd, 0xfe, 0xff, 0xff}};
	static constexpr uint8_t jump[]{0xe9, 0x2b, 2, 0, 0, 0x90}, skip[]{0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
	if (ghostfix_live_patches() || ghostfix_stop_requested()) return false;
	for (int i = 0; i < 3; ++i) {
		auto p = g_exe_base + sites[i];
		auto target = reinterpret_cast<void*>(p);
		if (!ghostfix_target::accessible(exe_image, p - 2, 8, true) ||
		    !ghostfix_target::bytes(p - 2, "\x84\xc0") || memcmp(target, expected[i], 6) ||
		    !loader->Patch(target, i ? skip : jump, 6)) {
			restore_branches();
			loader->Log("GhostFix: PlayerLeft branch %d unavailable, skipping repair", i);
			return false;
		}
		branch_edits[i] = target;
	}
	return true;
}
static void gf_apply_session_fix_scoped(int playerID, const char* src);
static void gf_run_session_fix(void* context) {
	const auto* a = static_cast<GfAction*>(context);
	if (!ghostfix_stop_requested()) gf_apply_session_fix_scoped(a->player, a->source);
}
static void gf_apply_session_fix(int playerID, const char* src) {
	GfAction a{playerID, src};
	if (!ghostfix_stop_requested() && g_player_scope) g_player_scope(playerID, &gf_run_session_fix, &a);
}
static void gf_apply_session_fix_scoped(int playerID, const char* src) {
	if (ghostfix_stop_requested()) return;
	uintptr_t s = g_session;
	uintptr_t vt = 0;
	if (s) {
		__try {
			vt = *reinterpret_cast<uintptr_t*>(s);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt = 0;
		}
	}
	if (!g_exe_base || playerID < 0 || playerID >= 64) {
		gf_log("fix[%s]: 参数/基址无效 (player=%d exe=%p)，跳过", src, playerID, (void*)g_exe_base);
		return;
	}
	if ((!s || vt != (g_exe_base + g_exe_layout->session_vtable)) && g_exe_base) {

		const uintptr_t fast = gf_find_session_via_net();
		if (fast) {
			s = fast;
			g_session = fast;
			__try {
				vt = *reinterpret_cast<uintptr_t*>(s);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				vt = 0;
			}
			gf_log("fix[%s]: S 未缓存 -> 链路查找命中 S=%p vtable=%p", src, (void*)s, (void*)vt);
		}
	}
	if (!s || vt != (g_exe_base + g_exe_layout->session_vtable)) {
		// 绝不在 hook 线程里扫描：内存扫描可耗时数十秒。定位由后台线程负责（见 gf_session_thread）。
		g_fix_pending_pid = playerID;
		g_fix_pending_ts = GetTickCount();
		gf_log("fix[%s]: S 未就绪 (S=%p vt=%p expect=%p)，跳过并记为待决 (player=%d)", src, (void*)s, (void*)vt,
		       (void*)(g_exe_base + g_exe_layout->session_vtable), playerID);
		return;
	}
	if (g_fix_last_pid == playerID && (GetTickCount() - g_fix_last_ts) < 1000) {
		gf_log("fix[%s]: 1 秒内已修复过 player=%d，跳过", src, playerID);
		return;
	}
	g_fix_last_pid = playerID;
	g_fix_last_ts = GetTickCount();
	if (InterlockedExchange(&g_in_playerleft, 1) != 0) {
		gf_log("fix[%s]: 重入，跳过 (player=%d)", src, playerID);
		return;
	}
	if (!g_player_exists || !g_player_exists(playerID)) {
		gf_log("fix[%s]: current Core bridge did not confirm player=%d; skipped", src, playerID);
		InterlockedExchange(&g_in_playerleft, 0);
		return;
	}
	if (!override_branches()) {
		// Do not correct a PCC after a rejected native repair.
		for (auto& id : g_kick_pid)
			InterlockedCompareExchange(&id, -1, playerID);
		InterlockedExchange(&g_in_playerleft, 0);
		return;
	}
	__try {
		gf_player_left_native(playerID, "now");
		gf_session_closed(playerID, src);
		typedef void(__fastcall * PlayerLeftFn)(void*, int, unsigned char);
		const PlayerLeftFn player_left = reinterpret_cast<PlayerLeftFn>(g_exe_base + g_exe_layout->player_left);
		gf_log("fix[%s]: 调用 PlayerLeft(S=%p player=%d netPlayerRemoved=1)", src, (void*)s, playerID);
		__try {
			player_left(reinterpret_cast<void*>(s), playerID, 1);
			gf_log("fix[%s]: PlayerLeft 正常返回 (player=%d)", src, playerID);
			if (g_fix_pending_pid == playerID) g_fix_pending_pid = -1;
			gf_app_ai_takeover(playerID, src);
		} __except (gf_exc_filter(GetExceptionInformation())) {
			const uintptr_t rva =
			    (ghostfix_target::inside(exe_image, gf_exc_addr, 1)) ? (gf_exc_addr - g_exe_base) : 0;
			gf_log("fix[%s]: PlayerLeft 抛异常 (player=%d) code=0x%08X addr=%p exe_rva=0x%llX", src, playerID,
			       gf_exc_code, (void*)gf_exc_addr, (unsigned long long)rva);
		}
	} __finally {
		restore_branches();
		InterlockedExchange(&g_in_playerleft, 0);
	}
}

// S 从"未知"变"已知"后补一次待决修复（src 标明触发来源）
static void gf_try_pending_fix(const char* src) {
	const LONG pid = g_fix_pending_pid;
	if (pid < 0) return;
	if (GetTickCount() - g_fix_pending_ts > g_kick_ctx_window_ms) {
		g_fix_pending_pid = -1;
		return;
	}
	uintptr_t s = g_session, vt = 0;
	if (s) {
		__try {
			vt = *reinterpret_cast<uintptr_t*>(s);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt = 0;
		}
	}
	if (!s || vt != (g_exe_base + g_exe_layout->session_vtable)) return;
	g_fix_pending_pid = -1;
	gf_log("fix-pending[%s]: S 已就绪，补一次修复 player=%d", src, static_cast<int>(pid));
	gf_apply_session_fix(static_cast<int>(pid), src);
}

// Session callbacks: validate the instance before retaining it.

static void fk_kick_entry_hook(const Arguments& args) {
	uintptr_t callbacks = args.rcx; // rcx = S
	uintptr_t rdx_v = args.rdx;     // rdx 低 32 位 = playerID
	const int playerID = static_cast<int>(static_cast<int32_t>(rdx_v));

	static volatile LONG s_n = 0;
	LONG c = InterlockedIncrement(&s_n);
	if (c <= 40) gf_log("fk-kick-entry(probe): #%ld this=%p player=%d", c, (void*)callbacks, playerID);

	gf_mark_kick(playerID, "entry");

	if (callbacks) {
		uintptr_t vt = 0;
		__try {
			vt = *reinterpret_cast<uintptr_t*>(callbacks);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt = 0;
		}
		if (vt == g_exe_base + g_exe_layout->session_vtable) {
			if (!g_session) {
				g_session = callbacks;
				gf_log("session: 由踢人入口探针缓存 S=%p", (void*)callbacks);
			}
			gf_try_pending_fix("pending-entry");
		}
	}
}

// ---------------------------------------------------------------------------

//   签名 (rcx=callbacks 对象, edx=playerID, r8b=netPlayerRemoved)
//   作用：确认"我们的调用是否真的进入官方 PlayerLeft"，并观测官方自身触发时的参数
// ---------------------------------------------------------------------------
static void fk_probe_playerleft(const Arguments& args) {
	uintptr_t rcx_v = args.rcx;
	uintptr_t rdx_v = args.rdx;
	uintptr_t r8_v = args.r8;
	static volatile LONG s_n = 0;
	LONG c = InterlockedIncrement(&s_n);
	// 官方 PlayerLeft 分发传进来的对象本身就是 S（vtable 校验后缓存）
	if (rcx_v && !g_session) {
		uintptr_t vt = 0;
		__try {
			vt = *reinterpret_cast<uintptr_t*>(rcx_v);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt = 0;
		}
		if (vt == g_exe_base + g_exe_layout->session_vtable) {
			g_session = rcx_v;
			gf_log("session: 由 PlayerLeft 探针缓存 S=%p", (void*)rcx_v);
			gf_try_pending_fix("pending-probe");
		}
	}
	if (c > 40) return;
	gf_log("fk-playerleft: #%ld callbacks=%p player=%d netPlayerRemoved=%d", c, (void*)rcx_v,
	       static_cast<int>(static_cast<int32_t>(rdx_v)), static_cast<int>(static_cast<unsigned char>(r8_v)));
}

// ---------------------------------------------------------------------------

// 会话构造函数的 rcx 是新对象，使用前仍须核对虚表。
// ---------------------------------------------------------------------------
static void fk_session_ctor_hook(const Arguments& args) {
	uintptr_t s = args.rcx; // rcx
	if (!s) return;
	g_session = s;
	uintptr_t vt = 0;
	__try {
		vt = *reinterpret_cast<uintptr_t*>(s);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		vt = 0;
	}
	gf_log("fk: session ctor -> S=%p vtable=%p", (void*)s, (void*)vt);
}

// Native kick funnel (edx = player, r8d = reason).

static void fk_kick_funnel_hook(const Arguments& args) {
	const int playerID = static_cast<int>(static_cast<int32_t>(args.rdx));
	const int reason = static_cast<int>(static_cast<int32_t>(args.r8));

	gf_mark_kick(playerID, "funnel");

	static volatile LONG s_n = 0;
	LONG c = InterlockedIncrement(&s_n);
	uintptr_t s = g_session;
	uintptr_t vt = 0;
	if (s) {
		__try {
			vt = *reinterpret_cast<uintptr_t*>(s);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			vt = 0;
		}
	}
	if (c <= 40)
		gf_log("fk-kick-funnel: #%ld player=%d reason=%d S=%p vtable=%p", c, playerID, reason, (void*)s,
		       (void*)vt);

	if (playerID <= 0 || playerID >= 64) { // 仅接受本修复覆盖的客机槽位
		if (c <= 20) gf_log("fk-kick-funnel: player=%d 是房主/无效，跳过", playerID);
		return;
	}

	const DWORD now = GetTickCount();
	if (playerID == g_funnel_pid && (now - g_funnel_ts) < 1000) return; // 去重
	g_funnel_pid = playerID;
	g_funnel_ts = now;
	gf_apply_session_fix(playerID, "funnel");
}

static void fk_kick_hook(const Arguments& args) {
	uintptr_t rcx_v = args.rcx; // NetKicked 消息对象
	if (!rcx_v) return;         // gf_observe guards the field reads with SEH.
	const int32_t reason = *reinterpret_cast<int32_t*>(rcx_v + 0x38); // m_eReason
	const int32_t kicked = *reinterpret_cast<int32_t*>(rcx_v + 0x3C); // 去重用
	if (kicked <= 0 || kicked >= 64) return;

	const DWORD now = GetTickCount();
	if (kicked == g_net_pid && (now - g_net_ts) < 500) return;
	g_net_pid = kicked;
	g_net_ts = now;

	gf_log("fk-kick: player=%d reason=%d", kicked, reason);
	gf_mark_kick(kicked, "netkicked");
	gf_apply_session_fix(kicked, "netkicked");
}

// Static Win64 entry shims are part of this DLL. Loader owns each trampoline,
// checks conflicts and publishes the original slot before enabling its detour.
extern "C" {
void* gf_originals[5]{};
void gf_net();
void gf_entry();
void gf_left();
void gf_ctor();
void gf_funnel();
void gf_observe(unsigned index, const Arguments* args) {
	InterlockedIncrement(&g_callbacks);
	__try {
		if (g_installed && !g_stop_requested) {
			switch (index) {
			case 0:
				fk_kick_hook(*args);
				break;
			case 1:
				fk_kick_entry_hook(*args);
				break;
			case 2:
				fk_probe_playerleft(*args);
				break;
			case 3:
				fk_session_ctor_hook(*args);
				break;
			case 4:
				fk_kick_funnel_hook(*args);
				break;
			}
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		gf_log("GhostFix: callback exception contained");
	}
	InterlockedDecrement(&g_callbacks);
}
}

bool ghostfix_bind(HookAPI* api) {
	const auto base = bind_exe(api);
	if (!base) return false;
	const auto& a = *g_exe_layout;
	const uintptr_t sites[]{a.net_kicked, a.kick_entry, a.player_left, a.session_ctor, a.kick_funnel};
	void (*const taps[])() = {gf_net, gf_entry, gf_left, gf_ctor, gf_funnel};
	for (int i = 0; i < 5; ++i) {
		if (!api->InstallHook(reinterpret_cast<void*>(base + sites[i]), reinterpret_cast<void*>(taps[i]),
		                      &gf_originals[i]))
			return false;
	}
	g_exe_base = base;
	return true;
}

void ghostfix_install() {
	const auto exe_base = g_exe_base;
	if (g_installed || g_thread_n || g_callbacks) {
		gf_log("ghostfix: 已处于安装态（exe=%p），忽略重入", (void*)exe_base);
		return;
	}
	if (!loader || !g_exe_layout || ghostfix_live_patches() || exe_base != exe_image.base || !g_player_exists ||
	    !g_player_scope || g_live_threads || g_callbacks) {
		gf_log("ghostfix: Global install refused: invalid bridge/domain or retained resources");
		return;
	}

	InterlockedExchange(&g_stop_requested, 0);
	if (g_stop_event) {
		CloseHandle(g_stop_event);
		g_stop_event = nullptr;
	}
	g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!g_stop_event) return;
	gf_log("ghostfix: install (exe=%p)", (void*)exe_base);

	// A Global module survives new games: no prior session or kick window may survive.
	g_session = 0;
	g_fix_pending_pid = -1;
	g_fix_last_pid = -1;
	g_fix_last_ts = 0;
	g_pl_req_pid = -1;
	g_funnel_pid = -1;
	g_net_pid = -1;
	g_funnel_ts = 0;
	g_net_ts = 0;
	g_kick_rr = 0;
	g_in_playerleft = 0;
	for (int i = 0; i < GF_KICK_SLOTS; ++i) {
		g_kick_pid[i] = -1;
		g_kick_ts[i] = 0;
	}
	if (!gf_start_thread(gf_player_left_thread, "player-left")) return;
	const HANDLE sh = gf_start_thread(gf_session_thread, "session-locator");
	gf_log("session: locator thread %s (budget=%u ms)", sh ? "已启动" : "未启动",
	       static_cast<unsigned>(g_scan_budget_ms));

	if (!sh) return;
	InterlockedExchange(&g_installed, 1);
}

void ghostfix_uninstall(void) {
	InterlockedExchange(&g_installed, 0);
	gf_stop_threads(5000);
	const DWORD deadline = GetTickCount();
	while (g_callbacks && GetTickCount() - deadline < 5000)
		Sleep(1);
	if (!g_thread_n && !g_callbacks) {
		g_session = 0;
		g_pl_req_pid = g_fix_pending_pid = -1;
		for (auto& id : g_kick_pid)
			id = -1;
	}
}

bool ghostfix_installed() {
	return g_installed != 0;
}
int ghostfix_live_threads(void) {
	return static_cast<int>(g_live_threads);
}
int ghostfix_stop_requested(void) {
	return static_cast<int>(g_stop_requested);
}
int ghostfix_live_patches(void) {
	int n = 0;
	for (const auto& patch : branch_edits)
		if (patch) ++n;
	return n;
}
int ghostfix_active_callbacks(void) {
	return static_cast<int>(g_callbacks);
}
