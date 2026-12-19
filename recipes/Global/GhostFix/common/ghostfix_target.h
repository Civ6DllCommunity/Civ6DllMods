#pragma once
#include <HookAPI.h>
#include <cstring>

// Loader owns the image identity. Only read the requested span if it belongs
// to that image and a single accessible mapping. No raw RVA fallback.
namespace ghostfix_target {
inline bool inside(const HookImageInfo& im, uintptr_t p, size_t n) {
	return im.base && p >= im.base && n && n <= im.imageSize && p - im.base <= im.imageSize - n &&
	       im.imageSize <= UINTPTR_MAX - im.base;
}
inline bool accessible(const HookImageInfo& im, uintptr_t p, size_t n, bool code) {
	if (!inside(im, p, n)) return false;
	MEMORY_BASIC_INFORMATION m{};
	if (!VirtualQuery(reinterpret_cast<void*>(p), &m, sizeof(m)) ||
	    reinterpret_cast<uintptr_t>(m.AllocationBase) != im.base || m.State != MEM_COMMIT ||
	    (m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || m.RegionSize < n ||
	    p - reinterpret_cast<uintptr_t>(m.BaseAddress) > m.RegionSize - n)
		return false;
	const auto mask = code ? PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY
	                       : PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY;
	return (m.Protect & mask) != 0;
}
template <size_t N> inline bool bytes(uintptr_t p, const char (&expected)[N]) {
	return std::memcmp(reinterpret_cast<const void*>(p), expected, N - 1) == 0;
}
} // namespace ghostfix_target
