#include <HookAPI.h>
#include <bcrypt.h>
#include <atomic>
#include "ghostfix_protocol.h"
#include "ghostfix_target.h"
#pragma comment(lib, "bcrypt.lib")

namespace {
using namespace ghostfix_wire;
HookAPI* api = nullptr;
SRWLOCK state_lock = SRWLOCK_INIT;
Packet session;
bool enabled = false;
std::atomic<uint64_t> requests{0};
using PccFn = void(__fastcall*)(void*);
PccFn original = nullptr;
struct Reply {
	Packet request;
	bool received = false, value = false;
};
thread_local Reply* waiting = nullptr;
bool snapshot(Packet& p) {
	AcquireSRWLockShared(&state_lock);
	bool ok = enabled;
	p = session;
	ReleaseSRWLockShared(&state_lock);
	return ok;
}
bool get_player(int id) {
	__try {
		return api->GetPlayer(id) != nullptr;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}
bool marked(int id) {
	if (!player(id)) return false;
	Reply r;
	if (!snapshot(r.request) || !capable(r.request)) return false;
	r.request.kind = MarkQuery;
	r.request.request = ++requests;
	r.request.player = id;
	r.request.result = 0;
	Reply* previous = waiting;
	waiting = &r;
	api->SendMessageTo(global_name, topic, &r.request, sizeof(r.request));
	waiting = previous;
	Packet current;
	return r.received && r.value && snapshot(current) && same(current, r.request);
}
void correct_pcc(void* object) {
	__try {
		auto msg = reinterpret_cast<unsigned char*>(object);
		if (!msg) return;
		int id = *reinterpret_cast<int32_t*>(msg + 0x18);
		if (player(id) && marked(id) && msg[0x1D] != 0) {
			msg[0x1D] = 0;
			if (api->IsDebugLogEnabled && api->IsDebugLogEnabled())
				api->Log("CCBGhostFixCore: PCC m_bkicked -> 0 player=%d", id);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) { /* invalid engine object: no repair */
	}
}
void __fastcall pcc_hook(void* object) {
	correct_pcc(object);
	if (original) original(object);
}
void on_message(const char* name, const void* data, size_t len) {
	Packet p, current;
	if (!valid(name, data, len, p) || !snapshot(current) || p.epoch != current.epoch) return;
	if (p.kind == Challenge) {
		if (!capable(p) || !p.request || p.player != -1 || p.result) return;
		AcquireSRWLockExclusive(&state_lock);
		bool ok = enabled && p.epoch == session.epoch && (!capable(session) || same(session, p));
		if (ok) {
			session.capability[0] = p.capability[0];
			session.capability[1] = p.capability[1];
		}
		ReleaseSRWLockExclusive(&state_lock);
		if (ok) {
			p.kind = Accepted;
			p.result = 1;
			api->SendMessageTo(global_name, topic, &p, sizeof(p));
		}
		return;
	}
	if (!capable(current) || !same(current, p)) return;
	if (p.kind == PlayerQuery && p.request && player(p.player) && !p.result) {
		p.kind = PlayerReply;
		p.result = get_player(p.player) ? 1 : 0;
		api->SendMessageTo(global_name, topic, &p, sizeof(p));
		return;
	}
	if (p.kind == MarkReply) {
		Reply* r = waiting;
		if (r && p.request == r->request.request && p.player == r->request.player && same(p, r->request)) {
			r->received = true;
			r->value = p.result == 1;
		}
	}
}
} // namespace
extern "C" __declspec(dllexport) int OnLoad(const HookContext* ctx) {
	if (!HookContext_IsCompatible(ctx)) return 0;
	api = HookAPI_Resolve(ctx);
	if (!api || !HookAPI_RequireAll(api, &HookAPI::Log, &HookAPI::RegisterMessageHandler,
	                                &HookAPI::SendMessageTo, &HookAPI::GetPlayer, &HookAPI::GetImageInfo,
	                                &HookAPI::ResolveByName, &HookAPI::InstallHook))
		return 0;

	HookImageInfo info{sizeof(info), kHookImageGameCoreXP2};
	if (!api->GetImageInfo(kHookImageGameCoreXP2, &info) || info.image != kHookImageGameCoreXP2) return 0;
	// GameCore::Messages::PlayerConnectionChange::Execute. Loader owns relocation.
	constexpr auto execute = HookName("?Execute@PlayerConnectionChange@Messages@GameCore@@UEBAXXZ");
	auto* target = ResolveByHookInfo(api, kHookImageGameCoreXP2, execute);
	const auto p = reinterpret_cast<uintptr_t>(target);
	// Guard both fields used by correct_pcc, not only the entry prologue.
	if (!ghostfix_target::accessible(info, p, 0x209, true) ||
	    !ghostfix_target::bytes(p, "\x4c\x8b\xdc\x55\x57\x49\x8d\xab\x28\xff\xff\xff") ||
	    !ghostfix_target::bytes(p + 0x13, "\x8b\x41\x18\x48\x8b\xf9\x83\xf8\x3f") ||
	    !ghostfix_target::bytes(p + 0x205, "\x80\x7f\x1d\x00")) {
		api->Log("CCBGhostFixCore: PCC symbol or layout unavailable");
		return 0;
	}
	Packet fresh;
	if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&fresh.epoch), sizeof(fresh.epoch),
	                    BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
	    !fresh.epoch)
		return 0;
	if (!api->RegisterMessageHandler(&on_message)) return 0;
	if (!api->InstallHook(target, reinterpret_cast<void*>(&pcc_hook), reinterpret_cast<void**>(&original)))
		return 0;
	AcquireSRWLockExclusive(&state_lock);
	session = fresh;
	enabled = true;
	ReleaseSRWLockExclusive(&state_lock);
	fresh.kind = Ready;
	api->SendMessageTo(global_name, topic, &fresh, sizeof(fresh));
	api->Log("CCBGhostFixCore: verified XP2 lifecycle/PCC bridge ready epoch=%llu", fresh.epoch);
	return 1;
}
extern "C" __declspec(dllexport) void OnUnload() {
	Packet p;
	AcquireSRWLockExclusive(&state_lock);
	p = session;
	enabled = false;
	session = {};
	ReleaseSRWLockExclusive(&state_lock);
	if (api && capable(p)) {
		p.kind = End;
		p.player = -1;
		p.request = 0;
		p.result = 0;
		api->SendMessageTo(global_name, topic, &p, sizeof(p));
	}
	// Runtime drains/removes the registered PCC hook before unloading this module.
	// Do not clear original here: teardown may still pass through its detour.
	if (api) api->Log("CCBGhostFixCore: lifecycle ended");
}
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(module);
	return TRUE;
}
