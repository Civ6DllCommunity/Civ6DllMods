// MomentAPI.cpp —— 把「历史时刻记录」能力暴露给 Gameplay Lua。
//
//   CustomMoments.Create(playerID, momentTypeName, plotX, plotY [, instanceText])
//
// 本文件由独立的 MomentProbe 插件改造而来，作为 Civ6BasePlugin_GameCore 的
// NewFeature/LuaAPI 模块并入。入口从 OnLoad/OnUnload 改为 MomentAPI_Init/Shutdown，
// 兼容检查与公共 API 依赖检查由总 dllmain.cpp 统一完成。
//
// 设计来源：civ6_reverse/anchors_and_todo.txt 的 [11]/[14]/[15]/[16]/[17]/[24] 节，
// 以及多次 loader 日志实证。
//
// ★ 关键修复（放弃静态偏移）：
//   之前用 pkGame + 0x1770 / +0x1790 猜 HistoryManager，两次都错：
//     +0x1770 -> 拿到外交对象，HandleMoment 静默 return，Timeline 无卡片；
//     +0x1790 -> 指向错误对象，HandleMoment 内部解引用崩溃 (EXCEPTION reading 0xc1)。
//   根因：符号库的相邻 thunk 与旧 IDB 偏移不可靠，不能用来算实例成员地址。
//   新方案：只信任引擎实传的 this —— hook HandleMoment 抓 rcx(=manager) 并拿
//   trampoline。若 Create 早于 hook 抓到 this，请求入队，抓到后补发。
//   不再做任何偏移运算。（曾试 hook Initialize 更早抓 this，但它破坏引擎初始化
//   导致崩溃，已撤销。）
//
// 其余技术事实（均已实证）：
//   1) HandleMoment = GameCore::Game::History::Manager::HandleMoment
//      Release 0x3004E0 / Final 更新前 0x212BC0 / 11-20 更新后 0x2132C0。
//      参数 (void* manager, Moment* moment)，__fastcall。
//   2) moment 96 字节；+0=TypeHash(uint32)、+4=ActingPlayer(int32)、
//      +8/+12=PlotX/Y(int32)、+16=Turn(int32)；+0x20..+0x5F 必须清零。
//   3) +72 = Localization::String*，可为 nullptr，引擎按 plot 地名兜底。
//   4) Lua 只传类型名字符串；C++ 内 api->MakeHash(name) 转 TypeHash。

#include "pch.h"
#include "HookAPI.h"
#include "MomentAPI.h"
#include <cstdint>
#include <cstring>
#include <cstdlib>

static HookAPI* g_api = nullptr;

using HandleMomentFn = void(__fastcall*)(void* /*manager*/, void* /*moment*/);
static HandleMomentFn g_orig = nullptr;
static void* g_manager = nullptr;          // hook 抓到的真实 HistoryManager this（唯一可信来源）
using ManagerCtorFn = void(__fastcall*)(void* /*this*/);
static ManagerCtorFn g_origCtor = nullptr;

// ---------------------------------------------------------------------------
// hook 定位信息
// ---------------------------------------------------------------------------
// HandleMoment：符号名主路径 + AOB 兜底 + 新 RVA 兜底
static const char* kHandleSym = "GameCore::Game::History::Manager::HandleMoment";
static const char* kHandleAob =
    "48 89 4C 24 08 55 53 57 48 8D AC 24 50 FE FF FF 48 81 EC B0 02 00 00";
// Manager 构造函数（1.5.5 RVA 0x2120B0，序言 24B 可安全 hook）
static const char* kCtorSym = "GameCore::Game::History::Manager::Manager";
static const char* kCtorAob =
    "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 54 41 55 41 56 41 57";

// ---------------------------------------------------------------------------
// 排队的 Create 请求（Create 早于 hook 抓到 manager 时暂存）
// ---------------------------------------------------------------------------
struct PendingMoment {
    uint32_t typeHash;
    int playerID;
    int plotX;
    int plotY;
    int32_t turn;
    char typeName[128];
    char text[1024];
    bool hasText;
};
static PendingMoment g_pending[16];
static int g_pendingCount = 0;

// ---------------------------------------------------------------------------
// 构造并提交一个 moment（只在拿到真实 manager 时调用）
// ---------------------------------------------------------------------------
// ★ 历史教训：RecordMoment 读 a2+72 的 Localization::String* 会访问 v30[-4]（长度），
//   用 loader 的 LocCreate/LocLookup 造 String 布局不兼容，在 String::Assign_1 崩；
//   提前 LocDestroy 又会导致悬垂指针。故彻底不再用这组 API。
// ★ 96B 全零构造，只填 +0/+4/+8/+12/+16；+72 写 Lua 侧拼好的成品 UTF-8
//   （buf[0..4]=长度、buf[8..]=文本，指针=buf+8，其 -4 正好是长度）。
//   这样既不依赖原版时刻提供模板，也不依赖模板继承的 ExtraData。

static bool SubmitMoment(void* manager, uint32_t typeHash, const char* typeName,
                         int playerID, int plotX, int plotY, int32_t turn,
                         const char* instanceText) {
    if (!g_api || !manager || !g_orig || !typeName || !*typeName) return false;

    // 全零 96B，不复制任何引擎模板。
    alignas(8) uint8_t moment[96] = {};
    std::memcpy(moment + 0, &typeHash, 4);
    std::memcpy(moment + 4, &playerID, 4);
    std::memcpy(moment + 8, &plotX, 4);
    std::memcpy(moment + 12, &plotY, 4);
    std::memcpy(moment + 16, &turn, 4);

    // 成品文本：Lua 侧已把占位符替换好。这里只做长度前缀包装。
    // ★ 绝不能 len=0：RecordMoment 判定空串后会走 plot 兜底并替换 +72，
    //   我们伪造的 buffer 不是真 String，被析构会堆破坏。无文本时用单个空格。
    const char* text = (instanceText && *instanceText) ? instanceText : " ";
    const size_t txtlen = std::strlen(text);
    // 前缀 32B：给引擎 String 负偏移留足空间；长度在 data-4，data 在 raw+32。
    void* raw = std::malloc(txtlen + 64);
    if (raw) {
        std::memset(raw, 0, txtlen + 64);
        const uint32_t len32 = (uint32_t)txtlen;
        std::memcpy(static_cast<char*>(raw) + 28, &len32, 4);
        std::memcpy(static_cast<char*>(raw) + 32, text, txtlen);
        void* textPtr = static_cast<char*>(raw) + 32;
        // ★ 模板实测 +72/+80/+88（0x48/0x50/0x58）是同一个 String 指针的三份拷贝。
        //   引擎 Moment 拷贝构造会读其中一份；只写 +72 会让另外两份为 null → -4 崩溃。
        std::memcpy(moment + 72, &textPtr, 8);
        std::memcpy(moment + 80, &textPtr, 8);
        std::memcpy(moment + 88, &textPtr, 8);
    } else {
        g_api->Log("[MomentAPI] WARNING: malloc failed for custom text; abort submit");
        return false;
    }

    g_orig(manager, moment);

    // raw buffer 保守不 free（引擎可能存指针；每局几条，泄漏可忽略）。
    return true;
}

// 排队的请求在拿到 manager 后补发
static void FlushPending() {
    if (!g_manager || !g_orig) return;
    for (int i = 0; i < g_pendingCount; ++i) {
        PendingMoment& p = g_pending[i];
        SubmitMoment(g_manager, p.typeHash, p.typeName, p.playerID,
                     p.plotX, p.plotY, p.turn,
                     p.hasText ? p.text : nullptr);
    }
    g_pendingCount = 0;
}

// ---------------------------------------------------------------------------
// 核心：记录一个自定义历史时刻
// ---------------------------------------------------------------------------
static bool CreateMoment(int playerID, const char* typeName,
                         int plotX, int plotY, const char* instanceText) {
    if (!g_api || !typeName || !*typeName) return false;

    const uint32_t typeHash = g_api->MakeHash(typeName);
    const int32_t turn = -1;

    // 只信任 hook 抓到的真实 manager；没有任何偏移猜测。
    if (g_manager && g_orig) {
        return SubmitMoment(g_manager, typeHash, typeName, playerID,
                            plotX, plotY, turn, instanceText);
    }

    // manager 还没抓到 —— 入队，等 HandleMoment hook 抓到后补发。
    if (g_pendingCount < (int)(sizeof(g_pending) / sizeof(g_pending[0]))) {
        PendingMoment& p = g_pending[g_pendingCount++];
        p.typeHash = typeHash;
        p.playerID = playerID;
        p.plotX = plotX;
        p.plotY = plotY;
        p.turn = turn;
        strncpy_s(p.typeName, sizeof(p.typeName), typeName, sizeof(p.typeName) - 1);
        p.hasText = (instanceText && *instanceText);
        if (p.hasText) {
            strncpy_s(p.text, sizeof(p.text), instanceText, sizeof(p.text) - 1);
        }
        return true;   // 已接受，稍后补发
    }
    g_api->Log("[MomentAPI] Create skipped: no manager and queue full");
    return false;
}

// ---------------------------------------------------------------------------
// Lua 绑定（Gameplay 域全局表 CustomMoments）
// ---------------------------------------------------------------------------
static constexpr int kLuaTNumber = 3;    // LUA_TNUMBER
static constexpr int kLuaTString = 4;    // LUA_TSTRING

static int ReadIntArg(void* L, int index, int fallback) {
    if (!g_api || g_api->LuaType(L, index) != kLuaTNumber) return fallback;
    return g_api->LuaToInteger(L, index);
}

// CustomMoments.Create(playerID, momentTypeName, plotX, plotY [, instanceText]) -> boolean
//   instanceText: Lua 侧已拼好的成品 UTF-8 句子（占位符在 Lua 里替换完）。
//   不传时 +72 留空，引擎按 plot 地名兜底。
static int lCreate(void* L) {
    if (!g_api) return 0;

    if (g_api->LuaType(L, 1) != kLuaTNumber ||
        g_api->LuaType(L, 2) != kLuaTString) {
        g_api->LuaPushBoolean(L, false);
        return 1;
    }
    const int playerID = g_api->LuaToInteger(L, 1);

    size_t len = 0;
    const char* typeName = g_api->LuaCheckLString(L, 2, &len);
    if (!typeName) {
        g_api->LuaPushBoolean(L, false);
        return 1;
    }

    const int plotX = ReadIntArg(L, 3, -9999);
    const int plotY = ReadIntArg(L, 4, -9999);

    const char* instanceText = nullptr;
    if (g_api->LuaType(L, 5) == kLuaTString) {
        size_t l = 0;
        instanceText = g_api->LuaCheckLString(L, 5, &l);
    }

    const bool ok = CreateMoment(playerID, typeName, plotX, plotY, instanceText);
    g_api->LuaPushBoolean(L, ok);
    return 1;
}

static void RegisterLuaGlobals(void* L) {
    if (!g_api || !L) return;
    g_api->LuaNewGlobalTable(L, "CustomMoments", 0, 1);
    g_api->LuaPushCFunctionField(L, -1, "Create",
                                 reinterpret_cast<void*>(&lCreate), "lCustomMomentCreate");
    g_api->LuaPop(L, 1);
    g_api->Log("[MomentAPI] CustomMoments.Create registered (gameplay lua_State=%p)", L);
}

// ---------------------------------------------------------------------------
// hook：Manager 构造函数（开局早期抓真实 HistoryManager this）
// ---------------------------------------------------------------------------
static void __fastcall HkManagerCtor(void* self) {
    if (self && !g_manager) g_manager = self;
    if (g_origCtor) g_origCtor(self);
}

// ---------------------------------------------------------------------------
// hook：HandleMoment 抓真实 manager this + 拿 trampoline
// ---------------------------------------------------------------------------
// manager 已由 Manager ctor hook 提前抓到；这里保留兜底 + 补发队列。
// 教训：hook Initialize（0x40 字节、初始化关键路径）会崩，已撤销。
static void __fastcall HkHandleMoment(void* self, void* moment) {
    if (self && moment) {
        if (!g_manager) g_manager = self;   // ctor hook 缺席时的兜底
        FlushPending();
    }
    if (g_orig) g_orig(self, moment);
}

// ---------------------------------------------------------------------------
// 模块入口
// ---------------------------------------------------------------------------
void MomentAPI_Init(HookAPI* api) {
    // 总 dllmain 已做 HookContext_IsCompatible + 一批公共 API 的 RequireAll。
    // 本模块额外需要下面 4 个（总入口清单未覆盖），单独检查。
    if (!HookAPI_RequireAll(api,
            &HookAPI::ResolveByPattern,
            &HookAPI::LuaType,
            &HookAPI::LuaToInteger,
            &HookAPI::LuaCheckLString)) {
        if (api) api->Log("[MomentAPI] skipped: required API missing");
        return;
    }
    g_api = api;
    g_manager = nullptr;
    g_orig = nullptr;
    g_origCtor = nullptr;
    g_pendingCount = 0;

    // 先注册 Lua（即使 hook 失败，脚本调用也只会入队或安全返回）。
    api->RegisterGameCoreScriptForGamePlay(&RegisterLuaGlobals);

    // hook HandleMoment：抓真实 manager this + 拿 trampoline（Create 提交必须用）。
    // 1.5.5 的 HookName/HookRva 只收 1 个参数，AOB 兜底改用 ResolveByPattern 独立调用。
    {
        const HookInfo byName = HookName(kHandleSym);
        void* target = ResolveByHookInfo(api, kHookImageGameCoreXP2, byName);
        if (!target) {
            const HookInfo byRva = HookRva(0x2132C0);
            target = ResolveByHookInfo(api, kHookImageGameCoreXP2, byRva);
        }
        if (!target) {
            target = api->ResolveByPattern(kHookImageGameCoreXP2, kHandleAob, kSectionText, 1);
        }
        if (!target) {
            api->Log("[MomentAPI] WARNING: HandleMoment not found - Create will queue forever");
            return;
        }
        void* orig = nullptr;
        if (!api->InstallHook(target, reinterpret_cast<void*>(&HkHandleMoment), &orig)) {
            api->Log("[MomentAPI] WARNING: InstallHook(HandleMoment) failed at %p", target);
            return;
        }
        g_orig = reinterpret_cast<HandleMomentFn>(orig);
        api->Log("[MomentAPI] hooked HandleMoment @ %p (trampoline %p)", target, orig);
    }

    // hook Manager 构造函数，开局早期抓真实 manager this。
    // 00:19 日志已实证 ctor this == HandleMoment self (match=1)，正式启用。
    {
        const HookInfo byName = HookName(kCtorSym);
        void* target = ResolveByHookInfo(api, kHookImageGameCoreXP2, byName);
        if (!target) {
            const HookInfo byRva = HookRva(0x2120B0);
            target = ResolveByHookInfo(api, kHookImageGameCoreXP2, byRva);
        }
        if (!target) {
            target = api->ResolveByPattern(kHookImageGameCoreXP2, kCtorAob, kSectionText, 1);
        }
        if (!target) {
            api->Log("[MomentAPI] WARNING: Manager ctor not found - early capture disabled");
        } else {
            void* orig = nullptr;
            if (!api->InstallHook(target, reinterpret_cast<void*>(&HkManagerCtor), &orig)) {
                api->Log("[MomentAPI] WARNING: InstallHook(Manager ctor) failed at %p", target);
            } else {
                g_origCtor = reinterpret_cast<ManagerCtorFn>(orig);
                api->Log("[MomentAPI] hooked Manager ctor @ %p (trampoline %p)", target, orig);
            }
        }
    }
    api->Log("[MomentAPI] loaded");
}

void MomentAPI_Shutdown() {
    // 钩子/脚本登记由 Loader 按 owner 统一回收；这里只断引用，避免 detour 跳回已卸载模块。
    g_api = nullptr;
    g_manager = nullptr;
    g_orig = nullptr;
    g_origCtor = nullptr;
    g_pendingCount = 0;
}
