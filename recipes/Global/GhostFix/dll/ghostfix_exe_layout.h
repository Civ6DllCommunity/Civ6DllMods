#pragma once
#include "ghostfix_target.h"

namespace ghostfix_layout {
// Only resolved image-relative offsets are stored here. Resolve once per Global lifetime.
struct Exe {
	uintptr_t config;
	uintptr_t get_status;
	uintptr_t set_status;
	uintptr_t session_ctor;
	uintptr_t kick_entry;
	uintptr_t player_left;
	uintptr_t net_kicked;
	uintptr_t player_record;
	uintptr_t kick_funnel;
	uintptr_t native_left;

	uintptr_t session_vtable, network_global;
	uintptr_t closing_patch, mode_patch, send_patch;
};

struct Binding {
	uintptr_t Exe::* field;
	const char* label;
	HookInfoExe ref;
};
// Symbol database keys from tools/rva_to_symbol.exe. The EXE entries are
// unnamed. Loader picks the DX11 / DX12 key and performs SymbolMatch.
inline constexpr Binding functions[] = {
    {&Exe::config, "config", {HookRva(0xfffc0), HookRva(0x100980)}},
    {&Exe::get_status, "get_status", {HookRva(0x1152f0), HookRva(0x115e10)}},
    {&Exe::set_status, "set_status", {HookRva(0x116ac0), HookRva(0x1175e0)}},
    {&Exe::session_ctor, "session_ctor", {HookRva(0x2710a0), HookRva(0x272130)}},
    {&Exe::kick_entry, "kick_entry", {HookRva(0x273490), HookRva(0x274570)}},
    {&Exe::player_left, "player_left", {HookRva(0x273f30), HookRva(0x275010)}},
    {&Exe::net_kicked, "net_kicked", {HookRva(0x80a0b0), HookRva(0x80b150)}},
    {&Exe::player_record, "player_record", {HookRva(0x8127d0), HookRva(0x813610)}},
    {&Exe::kick_funnel, "kick_funnel", {HookRva(0x8129a0), HookRva(0x8137e0)}},
    {&Exe::native_left, "native_left", {HookRva(0x812b40), HookRva(0x813980)}},
};

// Decode only a checked instruction inside an already resolved function.
// A RIP-relative reference follows the data even if it moves independently.
inline uintptr_t relative(uintptr_t operand) {
	int32_t disp;
	std::memcpy(&disp, reinterpret_cast<const void*>(operand), sizeof(disp));
	return operand + sizeof(disp) + disp;
}
inline bool resolve(HookAPI* api, const HookImageInfo& im, Exe& out) {
	using namespace ghostfix_target;
	Exe a{};
	struct Span {
		uintptr_t begin, end;
	};
	Span seen[sizeof(functions) / sizeof(functions[0])]{};
	size_t count = 0;
	for (const auto& f : functions) {
		const auto p = reinterpret_cast<uintptr_t>(ResolveByHookInfoExe(api, f.ref));
		const size_t extent = f.field == &Exe::player_left ? 0x390 : f.field == &Exe::kick_entry ? 0x38 : 32;
		if (!accessible(im, p, extent, true)) {
			api->Log("GhostFix: missing or invalid EXE binding: %s", f.label);
			return false;
		}
		for (size_t i = 0; i < count; ++i)
			if (p < seen[i].end && p + extent > seen[i].begin) return false;
		seen[count++] = {p, p + extent};
		a.*(f.field) = p - im.base;
	}

	const auto left = im.base + a.player_left, kick = im.base + a.kick_entry, ctor = im.base + a.session_ctor;
	// SessionCallbacks vtable in the constructor. Slots must refer to both
	// independently mapped methods, not a same-shaped neighbouring table.
	if (!bytes(ctor + 9, "\x48\x8d\x05")) return false;
	const auto vt = relative(ctor + 12);
	if (vt % sizeof(uintptr_t) || !accessible(im, vt, 56 * sizeof(uintptr_t), false)) return false;
	const auto slots = reinterpret_cast<const uintptr_t*>(vt);
	if (slots[20] != kick || slots[55] != left) return false;
	a.session_vtable = vt - im.base;

	// Require independent references to the same manager and cross-check the
	// player table stride and the native slot getter/setter call sites.
	if (!bytes(kick + 0x31, "\x48\x8b\x0d") || !bytes(left + 0x2b2, "\x48\x8b\x0d")) return false;
	const auto manager = relative(kick + 0x34);
	if (manager % sizeof(uintptr_t) || manager != relative(left + 0x2b5) ||
	    !accessible(im, manager, sizeof(uintptr_t), false))
		return false;
	a.network_global = manager - im.base;
	if (!bytes(left + 0x2bc, "\x48\xc1\xe7\x06\x48\x8b\xf0\x48\x03\xb8\xe0\x02\x00\x00") ||
	    !bytes(left + 0x2ad, "\xe8") || relative(left + 0x2ae) != im.base + a.config ||
	    !bytes(left + 0x374, "\xe8") || relative(left + 0x375) != im.base + a.get_status ||
	    !bytes(left + 0x382, "\xba\x01\x00\x00\x00\x48\x8b\xcf\xe8") ||
	    relative(left + 0x38b) != im.base + a.set_status)
		return false;

	// Several network diagnostics share the same calling convention.
	// Check the specific message tag at the resolved site's RIP reference.
	const auto net = im.base + a.net_kicked;
	if (!bytes(net, "\x48\x83\xec\x38\x8b\x41\x3c\x4d\x8b\xd0\x44\x8b\x49\x38\x4c\x8d\x05")) return false;
	const auto format = relative(net + 17);
	constexpr char tag[] = "NetKicked : m_eReason=%d m_iKickedPlayerID=%i";
	if (!accessible(im, format, sizeof(tag), false) ||
	    std::memcmp(reinterpret_cast<const void*>(format), tag, sizeof(tag)))
		return false;

	// Only accept the known branch semantics. If the body changes, skip
	// activation instead of searching for a similar sequence elsewhere.
	if (!bytes(left + 0x38, "\x84\xc0\x0f\x84\x2a\x02\x00\x00") ||
	    !bytes(left + 0x2cf, "\x84\xc0\x0f\x84\x87\x00\x00\x00") ||
	    !bytes(left + 0x2e4, "\x84\xc0\x0f\x84\xdd\xfe\xff\xff") ||
	    !bytes(im.base + a.player_record,
	           "\x40\x53\x48\x83\xec\x10\x44\x8b\x59\x28\x44\x8b\xca\x48\x8b\x59\x20") ||
	    !bytes(kick, "\x40\x55\x41\x57\x48\x8d\xac\x24\x48\xe0\xff\xff") ||
	    !bytes(left, "\x48\x89\x5c\x24\x18\x55\x56\x57\x41\x56\x41\x57\x48\x8d\xac\x24\x20\xe0\xff\xff") ||
	    !bytes(ctor, "\x40\x53\x48\x83\xec\x20") || !bytes(im.base + a.kick_funnel, "\x48\x89\x5c\x24\x08") ||
	    !bytes(im.base + a.native_left, "\x89\x54\x24\x10\x56\x57\x41\x56"))
		return false;
	a.closing_patch = a.player_left + 0x3a;
	a.mode_patch = a.player_left + 0x2d1;
	a.send_patch = a.player_left + 0x2e6;
	out = a;
	return true;
}
} // namespace ghostfix_layout
