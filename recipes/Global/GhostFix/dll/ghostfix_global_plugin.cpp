#include <HookAPI.h>
#include <bcrypt.h>
#include <atomic>
#include <mutex>
#include "ghostfix_protocol.h"
#include "ghostfix_core.h"
#pragma comment(lib, "bcrypt.lib")

namespace {
using namespace ghostfix_wire;
HookAPI* api = nullptr;
HMODULE retained = nullptr;
std::recursive_mutex lifecycle;
SRWLOCK state_lock = SRWLOCK_INIT;
Packet session;
bool active = false;
std::atomic<uint64_t> requests{0};
struct Reply {
	Packet request;
	bool received = false, value = false;
	void (*action)(void*) = nullptr;
	void* local = nullptr;
};
thread_local Reply* waiting = nullptr;

bool snapshot(Packet& p) {
	AcquireSRWLockShared(&state_lock);
	bool ok = active;
	p = session;
	ReleaseSRWLockShared(&state_lock);
	return ok;
}
void publish(const Packet& p, bool enabled) {
	AcquireSRWLockExclusive(&state_lock);
	session = p;
	active = enabled;
	ReleaseSRWLockExclusive(&state_lock);
}
bool player_scope(int id, void (*action)(void*), void* local) {
	if (!player(id) || !api) return false;
	Reply r;
	if (!snapshot(r.request)) return false;
	r.request.kind = PlayerQuery;
	r.request.player = id;
	r.request.request = ++requests;
	r.request.result = 0;
	r.action = action;
	r.local = local;
	Reply* previous = waiting;
	waiting = &r;
	api->SendMessageTo(core_name, topic, &r.request, sizeof(r.request));
	waiting = previous;
	Packet now;
	return r.received && r.value && snapshot(now) && same(now, r.request);
}
bool player_exists(int id) {
	return player_scope(id, nullptr, nullptr);
}
void stop() {
	publish({}, false); // workers fail closed before joining, without holding state_lock
	ghostfix_request_stop();
	ghostfix_uninstall();
	if (!ghostfix_live_threads() && !ghostfix_live_patches() && !ghostfix_active_callbacks()) {
		ghostfix_set_player_exists(nullptr);
		ghostfix_set_player_scope(nullptr);
		if (retained) {
			HMODULE h = retained;
			retained = nullptr;
			FreeLibrary(h);
		}
	}
	if (api)
		api->Log("CCBGhostFix: stopped patches=%d threads=%d callbacks=%d", ghostfix_live_patches(),
		         ghostfix_live_threads(), ghostfix_active_callbacks());
}
void on_message(const char* name, const void* data, size_t len) {
	Packet p;
	if (!valid(name, data, len, p)) return;
	if (p.kind == PlayerReply || p.kind == Accepted) {
		Reply* r = waiting;
		if (r && !r->received && same(r->request, p) && p.request == r->request.request &&
		    p.player == r->request.player &&
		    ((p.kind == Accepted && r->request.kind == Challenge) ||
		     (p.kind == PlayerReply && r->request.kind == PlayerQuery))) {
			r->received = true;
			r->value = p.result == 1;
			Packet current;
			if (r->value && r->action && snapshot(current) && same(current, p)) {
				// Still nested inside the Core SDK message guard: Core unload
				// drains this action before unmapping engine objects/code.
				r->action(r->local);
			}
		}
		return;
	}
	if (p.kind == MarkQuery) {
		Packet current;
		if (!p.request || !player(p.player) || !snapshot(current) || !same(current, p)) return;
		p.kind = MarkReply;
		p.result = ghostfix_kick_marked(p.player) ? 1 : 0;
		api->SendMessageTo(core_name, topic, &p, sizeof(p));
		return;
	}
	if (p.kind == End) {
		std::lock_guard<std::recursive_mutex> guard(lifecycle);
		Packet current;
		if (snapshot(current) && same(current, p) && !p.request && p.player == -1) stop();
		return;
	}
	if (p.kind != Ready || capable(p) || p.request || p.player != -1 || p.result) return;
	std::lock_guard<std::recursive_mutex> guard(lifecycle);
	Packet current;
	if (snapshot(current) || retained || ghostfix_live_threads() || ghostfix_live_patches() ||
	    ghostfix_active_callbacks())
		return;
	Reply r;
	r.request = p;
	r.request.kind = Challenge;
	r.request.request = ++requests;
	if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(r.request.capability), sizeof(r.request.capability),
	                    BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
	    !capable(r.request))
		return;
	Reply* previous = waiting;
	waiting = &r;
	api->SendMessageTo(core_name, topic, &r.request, sizeof(r.request));
	waiting = previous;
	if (!r.received || !r.value) return;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&on_message),
	                        &retained))
		return;
	ghostfix_set_player_exists(&player_exists);
	ghostfix_set_player_scope(&player_scope);
	ghostfix_install();
	if (!ghostfix_installed()) {
		api->Log("CCBGhostFix: session activation failed");
		stop();
		return;
	}
	publish(r.request, true);
	api->Log("CCBGhostFix: activated epoch=%llu hooks=5", p.epoch);
}
} // namespace
extern "C" __declspec(dllexport) int OnLoad(const HookContext* ctx) {
	if (!HookContext_IsCompatible(ctx)) return 0;
	api = HookAPI_Resolve(ctx);
	if (!api || !HookAPI_RequireAll(api, &HookAPI::Log, &HookAPI::RegisterMessageHandler,
	                                &HookAPI::SendMessageTo, &HookAPI::GetImageInfo, &HookAPI::ResolveByRva,
	                                &HookAPI::InstallHook, &HookAPI::Patch, &HookAPI::Unpatch))
		return 0;
	if (!ghostfix_bind(api)) {
		api->Log("CCBGhostFix: EXE binding, layout or hook check failed");
		return 0;
	}
	if (!api->RegisterMessageHandler(&on_message)) return 0;
	api->Log("CCBGhostFix: Global ready; waiting for verified XP2 bridge");
	return 1;
}
extern "C" __declspec(dllexport) void OnUnload() {
	std::lock_guard<std::recursive_mutex> guard(lifecycle);
	stop();
	// Retained workers keep a module reference; do not reuse its SDK table after unload.
	api = nullptr;
}
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(module);
	}
	if (reason == DLL_PROCESS_DETACH) ghostfix_request_stop();
	return TRUE;
}
