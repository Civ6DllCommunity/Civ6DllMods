// PolicyObsolescenceTiming_Targets.h —— 本模块依赖的地址与机器码事实，只适用于
// GameCore_XP2_FinalRelease.dll，Steam 1.0.12.74（build 1331792），
// sha256 4de40abf7c739f53c1f3f825863ace84dc220e5a42d87620e56fceaf3fbd4dc8。
//
// 五个钩子全部装在函数入口上。每个入口先按本构建的原始 RVA 取址
// （ResolveByRvaEx + kSectionImage，不经 SymbolMatch 矫正）并核对入口字节；
// 不符时再试 HookRva（Loader 按符号库重映射），重映射的结果也必须字节相符。
// 两条路都不符 -> 不挂钩，原因写进 Loader 日志（失败即关闭）。
//
// 符号名取自本构建的社区 IDA 库，未经 tools/rva_to_symbol.exe 核对；
// 评审时可运行（一次查完五个）：
//   tools\rva_to_symbol.exe -gamecore {0x3442f0,0x27da90,0x2829c0,0x284bb0,0x227580}
// 字节可用 IDA 在 0x180000000 + RVA 处核对。
#pragma once
#include <cstddef>
#include <cstdint>

namespace pot {

struct Target {
	const char* label;            // 日志里用的短名
	const char* symbol;           // 修饰名（待 rva_to_symbol 核对）
	uintptr_t rva;
	const unsigned char* bytes;   // 函数入口字节（本构建）
	size_t len;
};

// GameCore::Player::TurnManager::DoTurnActivate(bool)
inline constexpr unsigned char kBytesDoTurnActivate[] = {
	0x48, 0x8B, 0xC4, 0x48, 0x89, 0x48, 0x08, 0x55, 0x41, 0x55, 0x48, 0x8D, 0x68, 0xA1 };
// GameCore::Player::Culture::DoCulture()
inline constexpr unsigned char kBytesDoCulture[] = {
	0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x57, 0x41, 0x56 };
// GameCore::Player::Culture::ObsoletePolicies()
inline constexpr unsigned char kBytesObsoletePolicies[] = {
	0x40, 0x53, 0x56, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x58 };
// GameCore::Player::Culture::SetCulturalProgress(CivicTypes, FixedPointT<8>)
inline constexpr unsigned char kBytesSetCulturalProgress[] = {
	0x40, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x8D, 0xAC, 0x24, 0xD8, 0xFE, 0xFF, 0xFF };
// ProtoSignal<void(const T*)>::Dispatch —— 同形的 Dispatch 被链接器合并成这一份
// （符号库里记的是 Unit::Instance 那一个），回合激活里的几个信号都走它。
inline constexpr unsigned char kBytesDispatch[] = {
	0x40, 0x53, 0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x59, 0x08, 0x4C, 0x8B, 0xF2 };

inline constexpr Target kDoTurnActivate = {
	"Player::TurnManager::DoTurnActivate",
	"?DoTurnActivate@TurnManager@Player@GameCore@@QEAAX_N@Z",
	0x3442f0, kBytesDoTurnActivate, sizeof(kBytesDoTurnActivate) };
inline constexpr Target kDoCulture = {
	"Player::Culture::DoCulture",
	"?DoCulture@Culture@Player@GameCore@@QEAAXXZ",
	0x27da90, kBytesDoCulture, sizeof(kBytesDoCulture) };
inline constexpr Target kObsoletePolicies = {
	"Player::Culture::ObsoletePolicies",
	"?ObsoletePolicies@Culture@Player@GameCore@@QEAAXXZ",
	0x2829c0, kBytesObsoletePolicies, sizeof(kBytesObsoletePolicies) };
inline constexpr Target kSetCulturalProgress = {
	"Player::Culture::SetCulturalProgress",
	"?SetCulturalProgress@Culture@Player@GameCore@@QEAA_NW4CivicTypes@3@V?$FixedPointT@$07@@@Z",
	0x284bb0, kBytesSetCulturalProgress, sizeof(kBytesSetCulturalProgress) };
inline constexpr Target kDispatch = {
	"ProtoSignal<void(const T*)>::Dispatch",
	"?Dispatch@?$ProtoSignal@$$A6AXPEBVInstance@Unit@GameCore@@@ZU?$CollectorDefault@X@SignalBase@Message@3@@SignalBase@Message@GameCore@@QEAAXPEBVInstance@Unit@4@@Z",
	0x227580, kBytesDispatch, sizeof(kBytesDispatch) };

// 精确时机（"城市、单位结算之后的那个信号之前"）要用的数据：
//   GameCore::Context::Globals::ms_pkCurrentGame（数据，RVA 0xb8aa68）；[game+0x280] = 游戏信号块；
//   信号块 +0x9d8 = DoTurnActivate 在城市 / 单位 / 总督 / 贸易等结算之后、0x34482a 处派发的那个信号。
// 只有三个延后用的入口都按原始 RVA 匹配、并且代码本身确认了全局地址时才使用：
//   DoTurnActivate+0x521（RVA 0x344811）必须是 mov rax, [rip+disp32]（48 8B 05 xx xx xx xx），
//   且操作数正好是 映像基址 + kRvaCurrentGame。否则改用兜底时机（DoTurnActivate 返回之后）。
inline constexpr uintptr_t kRvaCurrentGame = 0xb8aa68;
inline constexpr size_t kOffGameSignals = 0x280;
inline constexpr size_t kOffSignalAfterUnits = 0x9d8;
inline constexpr size_t kOffLoadCurrentGame = 0x521;   // 相对 DoTurnActivate 入口

}  // namespace pot
