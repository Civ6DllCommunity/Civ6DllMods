#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

// Process-local, synchronous HookAPI messages. No pointers, text, endpoints or
// executable payloads. HookAPI supplies no sender identity; this capability is
// a stale/misrouted-message guard, not a sandbox against native process peers.
namespace ghostfix_wire {
inline constexpr char global_name[] = "CCBGhostFix";
inline constexpr char core_name[] = "CCBGhostFixCore";
inline constexpr char topic[] = "CCB.GhostFix.v1";
enum Kind : uint32_t { Ready = 1, Challenge, Accepted, PlayerQuery, PlayerReply, MarkQuery, MarkReply, End };
struct Packet {
	uint32_t magic = 0x43434746, version = 1, kind = 0, reserved = 0;
	uint64_t epoch = 0, request = 0, capability[2] = {};
	int32_t player = -1, result = 0;
};
static_assert(sizeof(Packet) == 56, "wire layout is fixed");
inline bool valid(const char* name, const void* data, size_t len, Packet& p) {
	if (!name || std::strcmp(name, topic) || !data || len != sizeof(p)) return false;
	std::memcpy(&p, data, sizeof(p));
	return p.magic == 0x43434746 && p.version == 1 && !p.reserved && p.epoch && p.kind >= Ready &&
	       p.kind <= End && p.result >= 0 && p.result <= 1;
}
inline bool capable(const Packet& p) {
	return p.capability[0] || p.capability[1];
}
inline bool same(const Packet& a, const Packet& b) {
	return a.epoch == b.epoch && a.capability[0] == b.capability[0] && a.capability[1] == b.capability[1];
}
inline bool player(int p) {
	return p >= 0 && p < 64;
}
} // namespace ghostfix_wire
