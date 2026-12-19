#pragma once
#include <HookAPI.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ghostfix_bind(HookAPI* api);
bool ghostfix_installed();

void ghostfix_install();
void ghostfix_uninstall(void);

void ghostfix_request_stop(void);

typedef bool (*GhostFixPlayerExistsFn)(int playerId);
void ghostfix_set_player_exists(GhostFixPlayerExistsFn fn);
typedef bool (*GhostFixPlayerScopeFn)(int playerId, void (*action)(void*), void* localContext);
void ghostfix_set_player_scope(GhostFixPlayerScopeFn fn);
bool ghostfix_kick_marked(int playerId);
int ghostfix_live_patches(void);
int ghostfix_active_callbacks(void);

int ghostfix_live_threads(void);   // 仍存活的 ghostfix 后台线程数（uninstall 后应为 0）
int ghostfix_stop_requested(void); // 1 = 已发出停止请求

#ifdef __cplusplus
}
#endif
