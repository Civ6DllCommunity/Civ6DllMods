// Derived from CityStateFounder / C6FW. See ../LICENSE.txt.
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>
#include "HookAPI.h"
#include "PlayerSnapshot.h"

namespace {
using namespace c6fw;
HookAPI* api;
constexpr HookImageId image = kHookImageGameCoreXP2;
constexpr uintptr_t kCfgArrayOff = 0x90;
constexpr uintptr_t kCfgStride = 0x20;
constexpr int kMaxPlayerSlot = 64;
void* g_game_context_pointer;
void* g_game_obj_getter_fn;
void* g_register_player_fn;
void* g_publish_player_ready_fn;
void* g_set_alive_rebuild_fn;
void* g_slot_status_fn;
void* g_set_slot_status_fn;
void* g_initialized_fn;
void* g_get_eras_fn;
void* g_first_era_fn;
void* g_set_start_position_fn;
void* g_native_city_create_fn;
void* g_empty_basic_string_fn;
void* g_basic_string_assign_fn;
void* g_initialize_listeners_fn;
void* g_turn_task_assembly_fn;
void* g_initialize_ai_fn;
void* g_set_starting_era_fn;
void* g_handicap_type_fn;
void* g_civ_level_fn;
void* g_set_leader_type_fn;
void* g_set_civilization_type_fn;
void* g_refresh_identity_fn;
void* g_set_civ_level_fn;
void* g_set_civ_short_text_fn;
void* g_set_civ_long_text_fn;
void* g_set_civ_adjective_fn;
void* g_get_player_color_fn;
void* g_set_player_color_fn;
void* g_cfg_mgr_fn;

void Log(const char* fmt, ...) {
	char message[1600]{};
	va_list args;
	va_start(args, fmt);
	vsnprintf_s(message, sizeof(message), _TRUNCATE, fmt, args);
	va_end(args);
	api->Log("%s", message);
}

// Coordinates belong to the Loader symbol database. Never add them to the image base.
bool ResolveBindings() {
	const auto state = api->GetSymbolDbState(image);
	if (state != kHookApiDbIdentical && state != kHookApiDbCrossVersion) return false;
	struct Entry { void** target; const char* symbol; uintptr_t reference; };
	const Entry functions[] = {
		{&g_game_obj_getter_fn, "?GetInstance@Manager@Player@GameCore@@SAAEBV123@XZ", 0x305dc0},
		{&g_register_player_fn, "?InitializePlayer@Manager@Player@GameCore@@QEAAPEAVInstance@23@AEBUInitializationParameters@23@@Z", 0x306a00},
		{&g_publish_player_ready_fn, "?Dispatch@?$ProtoSignal@$$A6AXPEBVInstance@Unit@GameCore@@@ZU?$CollectorDefault@X@SignalBase@Message@3@@SignalBase@Message@GameCore@@QEAAXPEBVInstance@Unit@4@@Z", 0x227580},
		{&g_set_alive_rebuild_fn, "?SetAlive@Instance@Player@GameCore@@QEAAX_N@Z", 0x2fa9b0},
		{&g_slot_status_fn, "?GetSlotStatus@Instance@Player@Configuration@GameCore@@QEBA?AW4SlotStatus@4@XZ", 0x16a2a0},
		{&g_set_slot_status_fn, "?SetSlotStatus@Instance@Player@Configuration@GameCore@@QEAAXW4SlotStatus@4@@Z", 0x16b830},
		{&g_initialized_fn, "GameCore::Player::Instance::IsInitialized", 0x2f9860},
		{&g_get_eras_fn, "?Get@Eras@Game@GameCore@@SAAEBV123@XZ", 0x1e5b20},
		{&g_first_era_fn, "?GetFirstEra@Instance@Shared@Era@Rules@GameCore@@QEAA?AW4EraTypes@5@XZ", 0x64e6f0},
		{&g_set_start_position_fn, "?SetLocation@StartingValues@Player@GameCore@@QEAAXAEAVInstance@23@AEBUPlotCoord@3@@Z", 0x2fab70},
		{&g_native_city_create_fn, "?Create@Cities@Player@GameCore@@QEAAPEAVInstance@City@3@AEBUInitializationParameters@53@AEBUParameters@Placement@53@_N@Z", 0x2649d0},
		{&g_empty_basic_string_fn, "?GetUniversalEmptyBasicString@Details@String@@YAPEBXXZ", 0x993b90},
		{&g_basic_string_assign_fn, "?Assign@?$BasicT@V?$StaticHeapAllocator@$04$0A@@Platform@@$00@String@@QEAA?B_NPEBD@Z", 0x993760},
		{&g_initialize_listeners_fn, "GameCore::Player::Instance::InitializeListeners", 0x2f9510},
		{&g_turn_task_assembly_fn, "?InitializePostLoad@Manager@Control@AI@GameCore@@QEAAXXZ", 0x401f80},
		{&g_initialize_ai_fn, "?InitializeAiSystems@Instance@Player@GameCore@@IEAAXXZ", 0x2f9360},
		{&g_set_starting_era_fn, "?SetStartingEra@Eras@Player@GameCore@@QEAAXW4EraTypes@3@@Z", 0x2c9480},
		{&g_handicap_type_fn, "?GetHandicapTypeID@Instance@Player@Configuration@GameCore@@QEBA?AW4HandicapTypes@4@XZ", 0x169ed0},
		{&g_civ_level_fn, "?GetCivilizationLevelTypeID@Instance@Player@Configuration@GameCore@@QEBA?AW4CivilizationLevelTypes@4@XZ", 0x169cc0},
		{&g_set_leader_type_fn, "?SetLeaderTypeName@Instance@Player@Configuration@GameCore@@QEAAXPEBD@Z", 0x16b650},
		{&g_set_civilization_type_fn, "?SetCivilizationTypeName@Instance@Player@Configuration@GameCore@@QEAAXPEBD@Z", 0x16b270},
		{&g_refresh_identity_fn, "?SetCivilizationDefaults@Instance@Player@Configuration@GameCore@@QEAA_NXZ", 0x16abb0},
		{&g_set_civ_level_fn, "?SetCivilizationLevelTypeName@Instance@Player@Configuration@GameCore@@QEAAXPEBD@Z", 0x16b1a0},
		{&g_set_civ_short_text_fn, nullptr, 0x16b250},
		{&g_set_civ_long_text_fn, nullptr, 0x16b180},
		{&g_set_civ_adjective_fn, "GameCore::Configuration::Player::Instance::SetCivilizationAdjective", 0x16ab90},
		{&g_get_player_color_fn, "?GetColor@Instance@Player@Configuration@GameCore@@QEBA?AW4PlayerColorTypes@4@XZ", 0x169e80},
		{&g_set_player_color_fn, "GameCore::Configuration::Player::Instance::SetColor", 0x16b380},
		{&g_cfg_mgr_fn, "GameCore::Configuration::Game::GetInstance", 0x164c10},
	};
	for (const auto& entry : functions) {
		void* named = entry.symbol ? api->ResolveByName(image, entry.symbol) : nullptr;
		void* mapped = api->ResolveByRva(image, entry.reference);
		if ((!named && !mapped) || (named && mapped && named != mapped)) {
			Log("DynamicCityState: unresolved or ambiguous function %s (%p)",
				entry.symbol ? entry.symbol : "unnamed", reinterpret_cast<void*>(entry.reference));
			return false;
		}
		*entry.target = named ? named : mapped;
	}
	// Only the data slot uses an AOB, generated by tools/aobgen.py data.
	constexpr char context[] = "48 C7 44 24 30 7D EE CB 7E | 48 8B 4C 24 30 | E8 ?? ?? ?? ?? | 48 8B 05 xx xx xx xx";
	g_game_context_pointer = ResolveDataByAob(api, image, context);
	return g_game_context_pointer && !ResolveDataByAob(api, image, context, 2);
}

void* game_player_from_slot(int slot) {
	return slot >= 0 && slot < kMaxPlayerSlot ? api->GetPlayer(slot) : nullptr;
}

bool csf_snapshot_reader(std::uintptr_t address, void* output, std::size_t size) {
	if (!address || !output || !size) return false;
	__try {
		std::memcpy(output, reinterpret_cast<const void*>(address), size);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool lua_check_string(void* L, int idx, std::string* out) {
	if (api->LuaType(L, idx) != 4) return false;
	if (api->LuaGetTop(L) < idx) return false;
	std::uint64_t len = 0;
	const char* s = api->LuaCheckLString(L, idx, &len);
	if (!s) return false;
	out->assign(s, static_cast<std::size_t>(len));
	return true;
}
void* player_config_by_slot(int slot) {
	__try {
		if (!g_cfg_mgr_fn) {
			Log("DynamicCityState cfg: manager accessor not resolved");
			return nullptr;
		}
		if (slot < 0 || slot >= kMaxPlayerSlot) {
			Log("DynamicCityState cfg: bad slot %d", slot);
			return nullptr;
		}
		using MgrFn = void* (*)();
		void* mgr = reinterpret_cast<MgrFn>(g_cfg_mgr_fn)();
		if (!mgr) {
			Log("DynamicCityState cfg: configuration manager is null (game not in a match?)");
			return nullptr;
		}
		void* base = *reinterpret_cast<void**>(
			reinterpret_cast<char*>(mgr) + kCfgArrayOff);
		if (!base) {
			Log("DynamicCityState cfg: player-config array base is null");
			return nullptr;
		}
		return reinterpret_cast<char*>(base) + static_cast<std::size_t>(slot) * kCfgStride;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

int lua_get_player_color_by_slot(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger) return 0;
	if (!g_cfg_mgr_fn || !g_get_player_color_fn) {
		Log("DynamicCityState.GetPlayerColorBySlot: helpers not resolved (XP2 only?)");
		return 0;
	}
	int slot = static_cast<int>(api->LuaToNumber(L, 1));
	void* cfg = player_config_by_slot(slot);
	if (!cfg) return 0;
	unsigned v = reinterpret_cast<unsigned (*)(void*)>(g_get_player_color_fn)(cfg);
	Log("DynamicCityState.GetPlayerColorBySlot: slot %d cfg=%p color=%u", slot, cfg, v);
	api->LuaPushInteger(L, static_cast<int>(v));
	return 1;
}

int lua_set_player_color_by_slot(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger) return 0;
	if (!g_cfg_mgr_fn || !g_set_player_color_fn) {
		Log("DynamicCityState.SetPlayerColorBySlot: helpers not resolved (XP2 only?)");
		return 0;
	}
	int slot = static_cast<int>(api->LuaToNumber(L, 1));
	unsigned color = static_cast<unsigned>(static_cast<int>(api->LuaToNumber(L, 2)));
	void* cfg = player_config_by_slot(slot);
	if (!cfg) return 0;
	unsigned before = 0;
	if (g_get_player_color_fn) {
		before = reinterpret_cast<unsigned (*)(void*)>(g_get_player_color_fn)(cfg);
	}
	reinterpret_cast<void (*)(void*, unsigned)>(g_set_player_color_fn)(cfg, color);
	unsigned after = 0;
	if (g_get_player_color_fn) {
		after = reinterpret_cast<unsigned (*)(void*)>(g_get_player_color_fn)(cfg);
	}
	Log("DynamicCityState.SetPlayerColorBySlot: slot %d cfg=%p %u -> %u (asked %u)",
			 slot, cfg, before, after, color);
	api->LuaPushInteger(L, static_cast<int>(after));
	return 1;
}
int lua_color_type_index(void* L) {
	if (!api->LuaPushInteger) return 0;
	if (!api->MakeHash) {
		Log("DynamicCityState.ColorTypeIndex: StrToType not resolved (XP2 only?)");
		return 0;
	}
	std::string name;
	if (!lua_check_string(L, 1, &name) || name.empty()) {
		Log("DynamicCityState.ColorTypeIndex: bad argument (string expected)");
		return 0;
	}
	unsigned v = api->MakeHash(name.c_str());
	Log("DynamicCityState.ColorTypeIndex: %s -> %u", name.c_str(), v);
	api->LuaPushInteger(L, static_cast<int>(v));
	return 1;
}
bool native_set_city_state_identity_text(void* cfg, const char* shortText,
										 const char* longText, const char* adjective) {
	if (!cfg || !g_civ_level_fn || !g_set_civ_short_text_fn ||
		!g_set_civ_long_text_fn || !g_set_civ_adjective_fn) return false;
	__try {
		if (reinterpret_cast<unsigned (*)(void*)>(g_civ_level_fn)(cfg) != 0xc2577075u)
			return false;
		using SetText = void (*)(void*, const char*);
		reinterpret_cast<SetText>(g_set_civ_short_text_fn)(cfg, shortText);
		reinterpret_cast<SetText>(g_set_civ_long_text_fn)(cfg, longText);
		reinterpret_cast<SetText>(g_set_civ_adjective_fn)(cfg, adjective);
		return true; // Caller must read the actual configuration back.
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int lua_set_city_state_identity_text(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger || !api->LuaGetTop || api->LuaGetTop(L) < 4) return 0;
	int slot = static_cast<int>(api->LuaToNumber(L, 1));
	if (slot < 0 || slot >= 62) return 0;
	std::string shortText, longText, adjective;
	if (!lua_check_string(L, 2, &shortText) || shortText.empty() ||
		!lua_check_string(L, 3, &longText) || longText.empty() ||
		!lua_check_string(L, 4, &adjective) || adjective.empty()) return 0;
	if (!native_set_city_state_identity_text(player_config_by_slot(slot),
											shortText.c_str(), longText.c_str(), adjective.c_str())) return 0;
	api->LuaPushInteger(L, 1);
	return 1;
}

bool native_prepare_player_identity(void* cfg, int slot,
									const char* civilization, const char* leader,
									unsigned expectedStatus = 5u) {
	if (!cfg || !civilization || !leader || !g_slot_status_fn ||
		!g_set_leader_type_fn || !g_set_civilization_type_fn ||
		!g_refresh_identity_fn) {
		return false;
	}
	__try {
		const unsigned status = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		if (status != expectedStatus) {
			Log("DynamicCityState.PreparePlayerIdentity: slot %d rejected: native status=%u (need %u)",
					 slot, status, expectedStatus);
			return false;
		}
		using SetIdentityFn = void (*)(void*, const char*);
		using RefreshIdentityFn = void (*)(void*);
		reinterpret_cast<SetIdentityFn>(g_set_leader_type_fn)(cfg, leader);
		reinterpret_cast<SetIdentityFn>(g_set_civilization_type_fn)(cfg, civilization);
		reinterpret_cast<RefreshIdentityFn>(g_refresh_identity_fn)(cfg);
		const unsigned afterStatus = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		if (afterStatus != expectedStatus) {
			Log("DynamicCityState.PreparePlayerIdentity: slot %d refresh changed native status to %u",
					 slot, afterStatus);
			return false;
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.PreparePlayerIdentity: slot %d native identity sequence faulted", slot);
		return false;
	}
}
bool native_prepare_closed_city_state(void* cfg, int slot,
									 const char* civilization, const char* leader) {
	if (!cfg || !g_set_civ_level_fn || !g_set_slot_status_fn ||
		!g_civ_level_fn || !g_slot_status_fn) return false;
	unsigned status = 0, level = 0;
	__try {
		status = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		level = reinterpret_cast<unsigned (*)(void*)>(g_civ_level_fn)(cfg);
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	if (status != 2u || level != 0u) {
		Log("DynamicCityState.PrepareClosedCityState: slot %d rejected status=%u level=%u",
				 slot, status, level);
		return false;
	}
	if (!native_prepare_player_identity(cfg, slot, civilization, leader, 2u))
		return false;
	__try {
		using Setter = void (*)(void*, const char*);
		reinterpret_cast<Setter>(g_set_civ_level_fn)(cfg, "CIVILIZATION_LEVEL_CITY_STATE");
		level = reinterpret_cast<unsigned (*)(void*)>(g_civ_level_fn)(cfg);
		if (level != 0xc2577075u) return false;
		reinterpret_cast<void (*)(void*, int)>(g_set_slot_status_fn)(cfg, 5);
		status = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		if (status != 5u) return false;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.PrepareClosedCityState: slot %d failed after identity preparation", slot);
		return false;
	}
	Log("DynamicCityState.PrepareClosedCityState: slot %d configured as dormant city-state; no player registered", slot);
	return true;
}

int lua_prepare_closed_city_state(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger || !api->LuaGetTop || api->LuaGetTop(L) < 3) return 0;
	const int slot = static_cast<int>(api->LuaToNumber(L, 1));
	if (slot < 0 || slot >= 62 || game_player_from_slot(slot)) return 0;
	std::string civilization, leader;
	if (!lua_check_string(L, 2, &civilization) || civilization.empty() ||
		!lua_check_string(L, 3, &leader) || leader.empty()) return 0;
	if (!native_prepare_closed_city_state(player_config_by_slot(slot), slot,
										  civilization.c_str(), leader.c_str())) return 0;
	api->LuaPushInteger(L, 1);
	return 1;
}
// Save games can preserve a registered player while losing its configuration.
// Never register a second player or transition an existing player through dormant.
bool restore_config(void* cfg, int slot, const char* civ, const char* leader) {
	if (!cfg) return false;
	__try {
		using Get = unsigned (*)(void*);
		const auto status = reinterpret_cast<Get>(g_slot_status_fn);
		const auto level = reinterpret_cast<Get>(g_civ_level_fn);
		const auto old = status(cfg);
		const auto priorLevel = level(cfg);
		constexpr unsigned minor = 0xc2577075u;
		if ((old != 1 && old != 2 && old != 5) || (priorLevel && priorLevel != minor)) {
			Log("DynamicCityState: unexpected saved slot %d status=%u level=%u", slot, old, priorLevel);
			return false;
		}
		if (!native_prepare_player_identity(cfg, slot, civ, leader, old)) return false;
		reinterpret_cast<void (*)(void*, const char*)>(g_set_civ_level_fn)(cfg, "CIVILIZATION_LEVEL_CITY_STATE");
		if (level(cfg) != minor) return false;
		if (old != 1) reinterpret_cast<void (*)(void*, int)>(g_set_slot_status_fn)(cfg, 1);
		return status(cfg) == 1;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int lua_restore_config(void* L) {
	if (api->LuaGetTop(L) < 3) return 0;
	const int slot = static_cast<int>(api->LuaToNumber(L, 1));
	if (slot < 0 || slot >= 62 || !game_player_from_slot(slot)) return 0;
	std::string civ, leader;
	if (!lua_check_string(L, 2, &civ) || civ.empty() ||
		!lua_check_string(L, 3, &leader) || leader.empty()) return 0;
	if (!restore_config(player_config_by_slot(slot), slot, civ.c_str(), leader.c_str())) return 0;
	api->LuaPushInteger(L, 1);
	return 1;
}

int lua_get_native_slot_status(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger || !g_slot_status_fn) return 0;
	const int slot = static_cast<int>(api->LuaToNumber(L, 1));
	void* cfg = player_config_by_slot(slot);
	if (!cfg) return 0;
	unsigned value = 0xffffffffu;
	__try {
		value = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.GetNativeSlotStatus: slot %d read faulted", slot);
		return 0;
	}
	api->LuaPushInteger(L, static_cast<int>(value));
	return 1;
}
int restore_slot_status_after_failure(void* cfg, int slot) {
	if (!cfg || !g_set_slot_status_fn || !g_slot_status_fn) return 0;
	__try {
		using SetSlotStatusFn = void (*)(void*, int);
		reinterpret_cast<SetSlotStatusFn>(g_set_slot_status_fn)(cfg, 5);
		const unsigned status = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		Log("DynamicCityState.ActivatePlayer: slot %d failure isolation restored native status=%u",
				 slot, status);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d failure isolation status restore faulted", slot);
	}
	return 0;
}

int preserve_active_slot_after_failure(void* cfg, int slot) {
	unsigned observedStatus = 0xffffffffu;
	if (cfg && g_slot_status_fn) {
		__try {
			observedStatus = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			observedStatus = 0xfffffffeu;
		}
	}
	Log("DynamicCityState.ActivatePlayer: slot %d failed after native alive/rebuild; preserving status=%u (expected 1) and isolating slot",
			 slot, observedStatus);
	return 0;
}

int fail_activate_after_stage(void* cfg, int slot, bool alivePublished) {
	return alivePublished
		? preserve_active_slot_after_failure(cfg, slot)
		: restore_slot_status_after_failure(cfg, slot);
}

void lua_snapshot_field(void* L, const char* name, int value) {
	api->LuaPushInteger(L, value);
	api->LuaSetField(L, -2, name);
}

int lua_snapshot_bad_pointer_count(const CsfSnapshotGroup& group) {
	return static_cast<int>(group.pointers[0].badMemberPointers +
							group.pointers[1].badMemberPointers);
}

int lua_snapshot_bad_id_count(const CsfSnapshotGroup& group) {
	return static_cast<int>(group.pointers[0].badMemberIds +
							group.pointers[1].badMemberIds + group.ids.badMemberIds);
}

int lua_snapshot_target_pointer_hits(const CsfSnapshotGroup& group) {
	return static_cast<int>(group.pointers[0].targetAddressHits +
							group.pointers[1].targetAddressHits);
}

int lua_snapshot_target_slot_hits(const CsfSnapshotGroup& group) {
	return static_cast<int>(group.pointers[0].targetSlotHits +
							group.pointers[1].targetSlotHits +
							group.ids.targetSlotHits);
}

constexpr std::uintptr_t kPlayerTurnTaskObjectOffset = 0x6B0;
constexpr std::uintptr_t kTurnTaskOwnerOffset = 0x90;
constexpr std::uintptr_t kTurnTaskVectorOffsets[3] = {0x1B8, 0x1D0, 0x1E8};
constexpr std::uintptr_t kTurnTaskVectorCapacityOffset = 0x8;
constexpr std::uintptr_t kTurnTaskVectorSizeOffset = 0x10;
constexpr unsigned int kTurnTaskMaxCapacity = 256;

struct TurnTaskVectorView {
	const void* data;
	unsigned int capacity;
	unsigned int size;
};

struct TurnTaskView {
	TurnTaskVectorView vectors[3];
	int ownerMatches;
	int read;
};

bool read_player_turn_tasks(void* player, TurnTaskView* out) {
	if (!player || !out) return false;
	TurnTaskView view{};
	__try {
		const std::uintptr_t playerAddress = reinterpret_cast<std::uintptr_t>(player);
		void* taskObject = *reinterpret_cast<void**>(
			playerAddress + kPlayerTurnTaskObjectOffset);
		if (!taskObject) return false;
		const std::uintptr_t taskAddress = reinterpret_cast<std::uintptr_t>(taskObject);
		view.ownerMatches = (*reinterpret_cast<void**>(
			taskAddress + kTurnTaskOwnerOffset) == player) ? 1 : 0;
		for (int i = 0; i < 3; ++i) {
			const std::uintptr_t vectorAddress = taskAddress + kTurnTaskVectorOffsets[i];
			view.vectors[i].data = *reinterpret_cast<void**>(vectorAddress);
			view.vectors[i].capacity = *reinterpret_cast<unsigned int*>(
				vectorAddress + kTurnTaskVectorCapacityOffset);
			view.vectors[i].size = *reinterpret_cast<unsigned int*>(
				vectorAddress + kTurnTaskVectorSizeOffset);
		}
		view.read = 1;
		*out = view;
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool turn_task_vector_empty_shape_ok(const TurnTaskVectorView& vector) {
	if (vector.size != 0) return false;
	if (vector.capacity > kTurnTaskMaxCapacity) return false;
	if (vector.size > vector.capacity) return false;
	if (vector.capacity != 0 && !vector.data) return false;
	return true;
}

int lua_snapshot_unsigned(unsigned int value) {
	return value > 0x7fffffffu ? 0x7fffffff : static_cast<int>(value);
}

int lua_get_player_snapshot(void* L) {
	if (!api->LuaPushInteger || !api->LuaSetField || !api->LuaCreateTable || !g_game_obj_getter_fn) return 0;

	int targetSlot = -1;
	if (api->LuaGetTop && api->LuaGetTop(L) >= 1) {
		if (!api->LuaToNumber) return 0;
		targetSlot = static_cast<int>(api->LuaToNumber(L, 1));
	}

	void* gameObj = nullptr;
	__try {
		using GetObjFn = void* (*)();
		gameObj = reinterpret_cast<GetObjFn>(g_game_obj_getter_fn)();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.GetPlayerSnapshot: GameObjGetter faulted");
	}

	void* targetPlayer = nullptr;
	if (targetSlot >= 0 && targetSlot < 64) {
		__try {
			targetPlayer = game_player_from_slot(targetSlot);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			Log("DynamicCityState.GetPlayerSnapshot: target slot %d lookup faulted", targetSlot);
		}
	}

	const auto snapshot = csf_take_player_snapshot(
		reinterpret_cast<std::uintptr_t>(gameObj), targetSlot,
		reinterpret_cast<std::uintptr_t>(targetPlayer), csf_snapshot_reader);
	TurnTaskView turnTasks{};
	const bool turnTasksRead = g_turn_task_assembly_fn != nullptr &&
		read_player_turn_tasks(targetPlayer, &turnTasks);
	api->LuaCreateTable(L, 0, 44);

	lua_snapshot_field(L, "read_status", static_cast<int>(snapshot.readStatus));
	lua_snapshot_field(L, "global_read_status", static_cast<int>(snapshot.global.readStatus));
	lua_snapshot_field(L, "global_list_state", static_cast<int>(snapshot.global.listState));
	lua_snapshot_field(L, "global_pointer_a_count",
					   static_cast<int>(snapshot.global.pointers[0].count));
	lua_snapshot_field(L, "global_pointer_b_count",
					   static_cast<int>(snapshot.global.pointers[1].count));
	lua_snapshot_field(L, "global_id_count", static_cast<int>(snapshot.global.ids.count));
	lua_snapshot_field(L, "global_pointer_a_shape",
					   static_cast<int>(snapshot.global.pointers[0].shape));
	lua_snapshot_field(L, "global_pointer_b_shape",
					   static_cast<int>(snapshot.global.pointers[1].shape));
	lua_snapshot_field(L, "global_id_shape", static_cast<int>(snapshot.global.ids.shape));
	lua_snapshot_field(L, "global_bad_member_pointer_count",
					   lua_snapshot_bad_pointer_count(snapshot.global));
	lua_snapshot_field(L, "global_bad_member_id_count",
					   lua_snapshot_bad_id_count(snapshot.global));
	lua_snapshot_field(L, "city_state_read_status",
					   static_cast<int>(snapshot.cityState.readStatus));
	lua_snapshot_field(L, "city_state_list_state",
					   static_cast<int>(snapshot.cityState.listState));
	lua_snapshot_field(L, "city_state_pointer_a_count",
					   static_cast<int>(snapshot.cityState.pointers[0].count));
	lua_snapshot_field(L, "city_state_pointer_b_count",
					   static_cast<int>(snapshot.cityState.pointers[1].count));
	lua_snapshot_field(L, "city_state_id_count",
					   static_cast<int>(snapshot.cityState.ids.count));
	lua_snapshot_field(L, "city_state_pointer_a_shape",
					   static_cast<int>(snapshot.cityState.pointers[0].shape));
	lua_snapshot_field(L, "city_state_pointer_b_shape",
					   static_cast<int>(snapshot.cityState.pointers[1].shape));
	lua_snapshot_field(L, "city_state_id_shape",
					   static_cast<int>(snapshot.cityState.ids.shape));
	lua_snapshot_field(L, "city_state_bad_member_pointer_count",
					   lua_snapshot_bad_pointer_count(snapshot.cityState));
	lua_snapshot_field(L, "city_state_bad_member_id_count",
					   lua_snapshot_bad_id_count(snapshot.cityState));
	lua_snapshot_field(L, "target_slot", snapshot.targetSlot);
	lua_snapshot_field(L, "target_slot_valid", snapshot.targetSlotValid ? 1 : 0);
	lua_snapshot_field(L, "target_pointer_found", snapshot.targetPointerFound ? 1 : 0);
	lua_snapshot_field(L, "global_target_pointer_hits",
					   lua_snapshot_target_pointer_hits(snapshot.global));
	lua_snapshot_field(L, "global_target_slot_hits",
					   lua_snapshot_target_slot_hits(snapshot.global));
	lua_snapshot_field(L, "city_state_target_pointer_hits",
					   lua_snapshot_target_pointer_hits(snapshot.cityState));
	lua_snapshot_field(L, "city_state_target_slot_hits",
					   lua_snapshot_target_slot_hits(snapshot.cityState));
	lua_snapshot_field(L, "target_slot_id_read", snapshot.targetSlotIdRead);
	lua_snapshot_field(L, "target_slot_id", snapshot.targetSlotId);
	lua_snapshot_field(L, "target_alive_read", snapshot.targetAliveRead);
	lua_snapshot_field(L, "target_alive", snapshot.targetAlive);
	lua_snapshot_field(L, "target_initialized_read", snapshot.targetInitializedRead);
	lua_snapshot_field(L, "target_initialized", snapshot.targetInitialized);

	lua_snapshot_field(L, "target_turn_tasks_read", turnTasksRead ? 1 : 0);
	lua_snapshot_field(L, "owner_matches", turnTasksRead ? turnTasks.ownerMatches : 0);
	lua_snapshot_field(L, "target_turn_tasks_a_size",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[0].size) : 0);
	lua_snapshot_field(L, "target_turn_tasks_a_capacity",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[0].capacity) : 0);
	lua_snapshot_field(L, "target_turn_tasks_b_size",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[1].size) : 0);
	lua_snapshot_field(L, "target_turn_tasks_b_capacity",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[1].capacity) : 0);
	lua_snapshot_field(L, "target_turn_tasks_c_size",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[2].size) : 0);
	lua_snapshot_field(L, "target_turn_tasks_c_capacity",
					   turnTasksRead ? lua_snapshot_unsigned(turnTasks.vectors[2].capacity) : 0);
	lua_snapshot_field(L, "game_available", gameObj ? 1 : 0);
	Log("DynamicCityState.GetPlayerSnapshot: game=%p targetSlot=%d target=%p read=%d global=(%d,%d) city=(%d,%d)",
			 gameObj, targetSlot, targetPlayer,
			 static_cast<int>(snapshot.readStatus),
			 static_cast<int>(snapshot.global.readStatus),
			 static_cast<int>(snapshot.global.listState),
			 static_cast<int>(snapshot.cityState.readStatus),
			 static_cast<int>(snapshot.cityState.listState));
	if (targetPlayer) {
		Log("DynamicCityState.GetPlayerSnapshot: turnTasks read=%d ownerMatch=%d A=%u/%u B=%u/%u C=%u/%u",
				 turnTasksRead ? 1 : 0, turnTasks.ownerMatches,
				 turnTasksRead ? turnTasks.vectors[0].size : 0,
				 turnTasksRead ? turnTasks.vectors[0].capacity : 0,
				 turnTasksRead ? turnTasks.vectors[1].size : 0,
				 turnTasksRead ? turnTasks.vectors[1].capacity : 0,
				 turnTasksRead ? turnTasks.vectors[2].size : 0,
				 turnTasksRead ? turnTasks.vectors[2].capacity : 0);
	}
	return 1;
}
int lua_has_game_player(void* L) {
	if (!api->LuaPushInteger || !api->LuaToNumber) return 0;
	int slot = static_cast<int>(api->LuaToNumber(L, 1));
	void* p = game_player_from_slot(slot);
	if (!p) {
		Log("DynamicCityState.HasGamePlayer: slot %d -> null", slot);
		return 0;
	}
	api->LuaPushInteger(L, 1);
	return 1;
}
int lua_publish_city_state_ready(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger || !g_publish_player_ready_fn ||
		!g_game_context_pointer || !g_initialized_fn || !g_civ_level_fn) return 0;
	const int slot=static_cast<int>(api->LuaToNumber(L,1));
	if (slot<0 || slot>=62) return 0;
	void* player=game_player_from_slot(slot);
	void* cfg=player_config_by_slot(slot);
	if (!player || !cfg) return 0;
	__try {
		if (!reinterpret_cast<int(*)(void*)>(g_initialized_fn)(player) ||
			reinterpret_cast<unsigned(*)(void*)>(g_civ_level_fn)(cfg)!=0xC2577075u ||
			!*(reinterpret_cast<unsigned char*>(player)+0x258)) return 0;
		auto* context=*reinterpret_cast<unsigned char**>(g_game_context_pointer);
		if (!context) return 0;
		auto* events=*reinterpret_cast<unsigned char**>(context+0x280);
		if (!events) return 0;
		reinterpret_cast<void(*)(void*,void*)>(g_publish_player_ready_fn)(events+0x8E8,player);
		Log("DynamicCityState.PublishCityStateReady: official notification returned for slot %d",slot);
	} __except(EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.PublishCityStateReady: notification faulted for slot %d",slot);
		return 0;
	}
	api->LuaPushInteger(L,1); return 1;
}
int lua_initialize_city_state_turn_tasks(void* L) {
	if (!api->LuaToNumber || !api->LuaPushInteger || !g_turn_task_assembly_fn ||
		!g_initialized_fn || !g_civ_level_fn || !g_slot_status_fn) return 0;
	const double requested = api->LuaToNumber(L, 1);
	if (!(requested >= 0 && requested < 62)) return 0;
	const int slot = static_cast<int>(requested);
	if (requested != slot) return 0;
	void* player = game_player_from_slot(slot);
	void* cfg = player_config_by_slot(slot);
	if (!player || !cfg) return 0;
	TurnTaskView before{}, after{};
	__try {
		auto* bytes = static_cast<unsigned char*>(player);
		if (!reinterpret_cast<int(*)(void*)>(g_initialized_fn)(player) ||
			reinterpret_cast<unsigned(*)(void*)>(g_civ_level_fn)(cfg) != 0xC2577075u ||
			reinterpret_cast<unsigned(*)(void*)>(g_slot_status_fn)(cfg) != 1u ||
			!bytes[0x258] || *reinterpret_cast<int*>(bytes + 0xD8) != slot) return 0;
		auto* cities = *reinterpret_cast<unsigned char**>(bytes + 0x6D0);
		if (!cities || !*reinterpret_cast<void**>(cities + 0xD0)) return 0;
		if (!read_player_turn_tasks(player, &before) || !before.ownerMatches) return 0;
		for (int i = 0; i < 3; ++i) {
			if (!turn_task_vector_empty_shape_ok(before.vectors[i])) {
				Log("DynamicCityState.InitializeCityStateTurnTasks: slot %d rejected nonempty/invalid group %d size=%u cap=%u",
					slot, i, before.vectors[i].size, before.vectors[i].capacity);
				return 0;
			}
		}
		auto* taskObject = *reinterpret_cast<void**>(bytes + kPlayerTurnTaskObjectOffset);
		Log("DynamicCityState.InitializeCityStateTurnTasks: slot %d before A=0 B=0 C=0", slot);
		reinterpret_cast<void(*)(void*)>(g_turn_task_assembly_fn)(taskObject);
		if (!read_player_turn_tasks(player, &after) || !after.ownerMatches) return 0;
		Log("DynamicCityState.InitializeCityStateTurnTasks: slot %d after A=%u/%u B=%u/%u C=%u/%u",
			slot, after.vectors[0].size, after.vectors[0].capacity,
			after.vectors[1].size, after.vectors[1].capacity,
			after.vectors[2].size, after.vectors[2].capacity);
		for (int i = 0; i < 3; ++i) {
			const auto& v = after.vectors[i];
			if (!v.data || v.size == 0 || v.size > v.capacity ||
				v.capacity > kTurnTaskMaxCapacity) return 0;
		}
	} __except(EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.InitializeCityStateTurnTasks: slot %d faulted; no automatic retry", slot);
		return 0;
	}
	api->LuaPushInteger(L, 1);
	return 1;
}

// Activation is irreversible once SetAlive publishes the player. Check the
// slot, registered object and list membership before issuing later operations.
int lua_activate_player(void* L) {
	if (!api->LuaPushInteger || !api->LuaToNumber) return 0;
	int slot = static_cast<int>(api->LuaToNumber(L, 1));
	if (slot < 0 || slot > 63) {
		Log("DynamicCityState.ActivatePlayer: slot %d out of range", slot);
		return 0;
	}
	struct StartPosition { int x; int y; };
	StartPosition startPosition{};
	bool hasStartPosition = false;
	bool alivePublished = false;
	if (api->LuaGetTop && api->LuaGetTop(L) >= 3) {
		startPosition.x = static_cast<int>(api->LuaToNumber(L, 2));
		startPosition.y = static_cast<int>(api->LuaToNumber(L, 3));
		hasStartPosition = true;
	}
	if (!g_game_obj_getter_fn || !g_register_player_fn || !g_set_alive_rebuild_fn ||
		!g_slot_status_fn || !g_set_slot_status_fn || !g_get_eras_fn ||
		!g_first_era_fn ||
		 !g_initialized_fn || !g_initialize_ai_fn ||
		 !g_set_starting_era_fn || !g_handicap_type_fn) {
		Log("DynamicCityState.ActivatePlayer: not resolved (XP2 only?)");
		return 0;
	}

	using GetObjFn = void* (*)();
	void* gameObj = reinterpret_cast<GetObjFn>(g_game_obj_getter_fn)();
	if (!gameObj) {
		Log("DynamicCityState.ActivatePlayer: no game object");
		return 0;
	}

	struct PlayerRecord {
		unsigned    id;
		unsigned    nativeTypeValue;
		unsigned    flags;
		unsigned char flag2;
		unsigned char pad[3];
	} rec;
	rec.id    = static_cast<unsigned>(slot);
	rec.nativeTypeValue = 0xffffffffu;
	rec.flags = 1u;
	rec.flag2 = 0;

	void* cfg = player_config_by_slot(slot);
	if (!cfg) return 0;
	unsigned nativeTypeValue = 0xffffffffu;
	unsigned dormantStatus = 0xffffffffu;
	__try {
		dormantStatus = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		nativeTypeValue = reinterpret_cast<unsigned (*)(void*)>(g_handicap_type_fn)(cfg);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d native config read faulted", slot);
		return 0;
	}
	if (dormantStatus != 5u) {
		Log("DynamicCityState.ActivatePlayer: slot %d rejected: native slot status=%u (need 5)",
				 slot, dormantStatus);
		return 0;
	}
	__try {
		using SetSlotStatusFn = void (*)(void*, int);
		reinterpret_cast<SetSlotStatusFn>(g_set_slot_status_fn)(cfg, 1);
		const unsigned afterStatus = reinterpret_cast<unsigned (*)(void*)>(g_slot_status_fn)(cfg);
		if (afterStatus != 1u) {
			Log("DynamicCityState.ActivatePlayer: slot %d native status setter readback=%u",
					 slot, afterStatus);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d native status setter faulted", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}
	rec.nativeTypeValue = nativeTypeValue;
	Log("DynamicCityState.ActivatePlayer: slot %d cfg=%p nativeTypeValue=%u status=%u",
			 slot, cfg, nativeTypeValue, dormantStatus);

	unsigned subsystemTypeKey = 0xffffffffu;
	__try {
		using ClanSourceFn = void* (*)();
		void* entry = reinterpret_cast<ClanSourceFn>(g_get_eras_fn)();
		if (!entry) return fail_activate_after_stage(cfg, slot, alivePublished);
		subsystemTypeKey = *reinterpret_cast<unsigned*>(
			reinterpret_cast<char*>(entry) + 0xB8);
		Log("DynamicCityState.ActivatePlayer: slot %d era index entry=%p primary=%u",
				 slot, entry, subsystemTypeKey);
		if (subsystemTypeKey == 0u || subsystemTypeKey == 0xffffffffu) {
			using DefaultTypeIndexFn = unsigned (*)(void*);
			subsystemTypeKey = reinterpret_cast<DefaultTypeIndexFn>(
				g_first_era_fn)(nullptr);
			Log("DynamicCityState.ActivatePlayer: slot %d era default type index=%u",
					 slot, subsystemTypeKey);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d config index lookup faulted", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}
	if (subsystemTypeKey == 0xffffffffu) {
		Log("DynamicCityState.ActivatePlayer: slot %d invalid configuration index", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}

	if (game_player_from_slot(slot)) {
		Log("DynamicCityState.ActivatePlayer: slot %d already has a game-side player; refusing re-registration",
				 slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}

	using RegisterFn = void* (*)(void*, void*);
	void* created = nullptr;
	__try {
		created = reinterpret_cast<RegisterFn>(g_register_player_fn)(gameObj, &rec);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d player registration faulted", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}
	Log("DynamicCityState.ActivatePlayer: slot %d register -> %p (flags=0x%x)",
			 slot, created, rec.flags);

	void* player = game_player_from_slot(slot);
	if (!player || !created || created != player) {
		Log("DynamicCityState.ActivatePlayer: slot %d register result does not match the game-side player", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}

	__try {
		const auto* bytes = reinterpret_cast<const unsigned char*>(player);
		const unsigned registeredSlot = *reinterpret_cast<const unsigned*>(bytes + 0xd8);
		const bool initializedByField = bytes[0x83a] != 0;
		const bool initializedByGate = reinterpret_cast<int (*)(void*)>(g_initialized_fn)(player) != 0;
		if (!initializedByField || !initializedByGate || registeredSlot != static_cast<unsigned>(slot)) {
			Log("DynamicCityState.ActivatePlayer: slot %d registration incomplete (initialized=%u actualSlot=%u)",
					 slot, static_cast<unsigned>(bytes[0x83a]), registeredSlot);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d registration readback faulted", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}

	if (!g_set_alive_rebuild_fn) {
		Log("DynamicCityState.ActivatePlayer: SetAliveAndRebuild is not resolved");
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}

	if (hasStartPosition && !g_set_start_position_fn) {
		Log("DynamicCityState.ActivatePlayer: start-position helper is not resolved");
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}
	__try {
		using SetAliveFn = void (*)(void*, unsigned char);
		reinterpret_cast<SetAliveFn>(g_set_alive_rebuild_fn)(player, 1);
		const auto* bytes = reinterpret_cast<const unsigned char*>(player);
		if (bytes[0x258] == 0) {
			Log("DynamicCityState.ActivatePlayer: slot %d native SetAlive did not set +0x258", slot);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
		alivePublished = true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d native SetAlive/rebuild faulted", slot);
		bool publishedDuringFault = false;
		__try {
			publishedDuringFault = *reinterpret_cast<const unsigned char*>(
				reinterpret_cast<const char*>(player) + 0x258) != 0;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			publishedDuringFault = false;
		}
		return fail_activate_after_stage(cfg, slot, publishedDuringFault);
	}

	if (hasStartPosition) {
		__try {
			using SetStartPositionFn = void (*)(void*, void*, const StartPosition*);
			reinterpret_cast<SetStartPositionFn>(g_set_start_position_fn)(
				reinterpret_cast<char*>(player) + 0x778, player, &startPosition);
			Log("DynamicCityState.ActivatePlayer: slot %d native start position=(%d,%d)",
					 slot, startPosition.x, startPosition.y);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			Log("DynamicCityState.ActivatePlayer: slot %d native start-position write faulted", slot);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
	}

	if (g_initialize_listeners_fn) {
		using SetFieldFn = void (*)(void*);
		__try {
			reinterpret_cast<SetFieldFn>(g_initialize_listeners_fn)(player);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			Log("DynamicCityState.ActivatePlayer: slot %d player field setup faulted", slot);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
	}

	if (g_set_starting_era_fn) {
		__try {
			using SubsysSetFn = void (*)(void*, unsigned);
			void* subsys = *reinterpret_cast<void**>(
				reinterpret_cast<std::uintptr_t>(player) + 0x738);
			Log("DynamicCityState.ActivatePlayer: slot %d subsys=%p idx=%u", slot, subsys, subsystemTypeKey);
			if (!subsys) return fail_activate_after_stage(cfg, slot, alivePublished);
			reinterpret_cast<SubsysSetFn>(g_set_starting_era_fn)(subsys, subsystemTypeKey);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			Log("DynamicCityState.ActivatePlayer: slot %d subsys write faulted", slot);
			return fail_activate_after_stage(cfg, slot, alivePublished);
		}
	}

	using ActivateFn = void (*)(void*);
	__try {
		reinterpret_cast<ActivateFn>(g_initialize_ai_fn)(player);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.ActivatePlayer: slot %d native activation faulted", slot);
		return fail_activate_after_stage(cfg, slot, alivePublished);
	}
	Log("DynamicCityState.ActivatePlayer: slot %d player=%p conditional callback returned (subsystemValue=%u)",
			 slot, player, subsystemTypeKey);

	api->LuaPushInteger(L, 1);
	return 1;
}
// Use the XP2 placement path with an engine-owned empty string. Gameplay
// also verifies the owner at the target coordinates after this call.
int lua_create_city_native(void* L) {
	if (!api->LuaPushInteger || !api->LuaToNumber || !api->LuaGetTop || !g_native_city_create_fn ||
		!g_empty_basic_string_fn || !g_basic_string_assign_fn ||
		api->LuaGetTop(L) < 4) return 0;
	const int slot = static_cast<int>(api->LuaToNumber(L, 1));
	const int x = static_cast<int>(api->LuaToNumber(L, 2));
	const int y = static_cast<int>(api->LuaToNumber(L, 3));
	std::uint64_t requestedNameLen = 0;
	const char* requestedName = (api->LuaType(L, 4) == 4)
		? api->LuaCheckLString(L, 4, &requestedNameLen) : nullptr;

	if (slot < 0 || slot > 63 || !requestedName || requestedNameLen > 0) {
		Log("DynamicCityState.CreateCityNative: bad arguments slot=%d xy=(%d,%d)",
				 slot, x, y);
		return 0;
	}
	void* player = game_player_from_slot(slot);
	if (!player) {
		Log("DynamicCityState.CreateCityNative: slot %d has no game-side player", slot);
		return 0;
	}
	void* cityManager = nullptr;
	__try {
		cityManager = *reinterpret_cast<void**>(
			reinterpret_cast<std::uintptr_t>(player) + 0x6D0);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.CreateCityNative: slot %d city-manager read faulted", slot);
		return 0;
	}
	if (!cityManager) {
		Log("DynamicCityState.CreateCityNative: slot %d city manager is null", slot);
		return 0;
	}

	const char* emptyBasicString = nullptr;
	__try {
		using EmptyBasicStringFn = const char* (*)();
		emptyBasicString = reinterpret_cast<EmptyBasicStringFn>(g_empty_basic_string_fn)();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.CreateCityNative: EmptyBasicString fault code=0x%08X",
				 static_cast<unsigned>(GetExceptionCode()));
		return 0;
	}
	if (!emptyBasicString) {
		Log("DynamicCityState.CreateCityNative: EmptyBasicString returned null");
		return 0;
	}

	const char* residentName = emptyBasicString;
	__try {
		using BasicStringAssignFn = std::uint64_t (*)(const char**, const char*);
		const std::uint64_t assignResult =
			reinterpret_cast<BasicStringAssignFn>(g_basic_string_assign_fn)(
				&residentName, requestedName);
		if (!assignResult || !residentName) {
			Log("DynamicCityState.CreateCityNative: BasicStringAssign returned failure");
			return 0;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.CreateCityNative: BasicStringAssign fault code=0x%08X",
				 static_cast<unsigned>(GetExceptionCode()));
		return 0;
	}

	struct NativeCityArgs {
		std::int32_t unknown0 = -1;
		std::int32_t unknown4 = -1;
		std::int32_t unknown8 = -1;
		std::int32_t unknownC = 0;
		const char* name = nullptr; // +0x10, engine resident/count-prefixed
		std::uint8_t nameMode = 1;  // +0x18
		std::uint8_t copyField = 1; // +0x19
		std::uint16_t reserved = 0;
		std::int32_t reserved2 = -1; // +0x1c, official conversion sentinel
	} args{};
	args.unknown0 = -1;
	args.unknown4 = -1;
	args.unknown8 = -1;
	args.unknownC = 0;
	args.name = residentName;
	args.nameMode = 1;
	args.copyField = 1;
	static_assert(offsetof(NativeCityArgs, name) == 0x10);
	static_assert(offsetof(NativeCityArgs, nameMode) == 0x18);
	static_assert(offsetof(NativeCityArgs, copyField) == 0x19);
	const int xy[2] = {x, y};
	void* city = nullptr;
	__try {
		using CreateCityFn = void* (*)(void*, NativeCityArgs*, const int*,
									   unsigned char);
		city = reinterpret_cast<CreateCityFn>(g_native_city_create_fn)(
			cityManager, &args, xy, 0);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		Log("DynamicCityState.CreateCityNative: slot %d native call fault code=0x%08X",
				 slot, static_cast<unsigned>(GetExceptionCode()));
		return 0;
	}
	Log("DynamicCityState.CreateCityNative: slot %d xy=(%d,%d) city=%p", slot, x, y, city);
	if (!city) return 0;
	api->LuaPushInteger(L, 1);
	return 1;
}

// Keep malformed Lua arguments out of the engine, including NaN and empty stacks.
template<int (*Callback)(void*)>
int Invoke(void* L) {
	if constexpr (Callback != lua_color_type_index) {
		if (api->LuaType(L, 1) != 3) return 0;
		const double slot = api->LuaToNumber(L, 1);
		if (!(slot >= 0 && slot < 62) || slot != static_cast<int>(slot)) return 0;
	}
	if constexpr (Callback == lua_set_player_color_by_slot) {
		if (api->LuaType(L, 2) != 3) return 0;
		const double color = api->LuaToNumber(L, 2);
		if (!(color >= INT_MIN && color <= INT_MAX) || color != static_cast<int>(color)) return 0;
	}
	if constexpr (Callback == lua_activate_player || Callback == lua_create_city_native) {
		for (int i = 2; i <= 3; ++i) {
			if (api->LuaType(L, i) != 3) return 0;
			const double coord = api->LuaToNumber(L, i);
			if (!(coord >= 0 && coord <= INT_MAX) || coord != static_cast<int>(coord)) return 0;
		}
	}
	__try {
		return Callback(L);
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION
		? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		Log("DynamicCityState: game object unavailable");
		return 0;
	}
}

void Register(void* L) {
	constexpr char name[] = "DynamicCityStateNative";
	api->LuaGetField(L, kHookApiLuaGlobal, name);
	const bool vacant = api->LuaType(L, -1) == 0;
	api->LuaPop(L, 1);
	if (!vacant) {
		api->Log("DynamicCityState: occupied namespace");
		return;
	}
	api->LuaNewGlobalTable(L, name, 0, 12);
	auto bind = [L](const char* key, int (*fn)(void*)) {
		api->LuaPushCFunctionField(L, -1, key, reinterpret_cast<void*>(fn), key);
	};

	bind("GetNativeSlotStatus", Invoke<lua_get_native_slot_status>);
	bind("HasGamePlayer", Invoke<lua_has_game_player>);
	bind("RestoreCityStateConfig", Invoke<lua_restore_config>);
	bind("PrepareClosedCityState", Invoke<lua_prepare_closed_city_state>);
	bind("ActivatePlayer", Invoke<lua_activate_player>);
	bind("GetPlayerSnapshot", Invoke<lua_get_player_snapshot>);
	bind("ColorTypeIndex", Invoke<lua_color_type_index>);
	bind("SetPlayerColorBySlot", Invoke<lua_set_player_color_by_slot>);
	bind("GetPlayerColorBySlot", Invoke<lua_get_player_color_by_slot>);
	bind("CreateCityNative", Invoke<lua_create_city_native>);
	bind("SetCityStateIdentityText", Invoke<lua_set_city_state_identity_text>);
	bind("PublishCityStateReady", Invoke<lua_publish_city_state_ready>);
	bind("InitializeCityStateTurnTasks", Invoke<lua_initialize_city_state_turn_tasks>);
	api->LuaPop(L, 1);
}
}

extern "C" __declspec(dllexport) int OnLoad(HookContext* ctx) {
	if (!HookContext_IsCompatible(ctx) || !ctx->Query) return 0;
	api = HookAPI_Resolve(ctx);
	if (!HookAPI_RequireAll(api, &HookAPI::Log, &HookAPI::RegisterGameCoreScriptForGamePlay,
		&HookAPI::LuaGetField,
		&HookAPI::LuaType,
		&HookAPI::LuaPop,
		&HookAPI::LuaNewGlobalTable,
		&HookAPI::LuaPushCFunctionField,
		&HookAPI::GetSymbolDbState,
		&HookAPI::GetImageInfo,
		&HookAPI::ResolveByPattern,
		&HookAPI::ResolveByName,
		&HookAPI::ResolveByRva,
		&HookAPI::GetPlayer,
		&HookAPI::MakeHash,
		&HookAPI::LuaCheckLString,
		&HookAPI::LuaGetTop,
		&HookAPI::LuaPushInteger,
		&HookAPI::LuaToNumber,
		&HookAPI::LuaSetField,
		&HookAPI::LuaCreateTable)) return 0;
	if (!ResolveBindings()) return 0;
	api->RegisterGameCoreScriptForGamePlay(Register);
	return 1;
}

extern "C" __declspec(dllexport) void OnUnload() {}
BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
