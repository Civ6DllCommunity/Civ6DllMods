// SyncArchiveIndex_Targets.h —— SyncArchiveIndex 依赖的地址与字节指纹（两份 exe 各一张表）。
//
// 来源：github.com/bingyang1132/civ6-performance（MIT）的 plugins/SyncFix/src/SyncFixTargets.h，
// 由该仓库的 SyncFix/tools/gen_targets.py 从磁盘上的两个 exe 只读核对后生成；数值原样照搬，不要手改。
// 适用构建（Steam 1.0.12.74）：
//   CivilizationVI_DX12.exe   sha256 9d5c0ce047493126a3b0606cabc7f8b03e203c19cf107588784647005045bc39
//   CivilizationVI.exe (DX11) sha256 080928a2820d341f4dfaa07877d7b11a6a1a007752c39f09330a70993b10456b
//
// 每一项 = { 名字, RVA, 长度, 该字节范围的 FNV-1a 64 }。运行期对内存里的这段字节重算哈希，
// 任何一项对不上 -> 整个模块不装（见 SyncArchiveIndex.cpp 的 VerifyRanges）。
// RVA 是**当前映像**的原始 RVA（GetImageInfo 的基址 + RVA），不经 SymbolMatch 矫正：
// 函数体内部的偏移只在这一个构建上成立，靠整段字节核对确认，而不是靠符号对齐。
// 符号名可用 tools/rva_to_symbol.exe -dx12 / -dx11 <RVA> 补查（见本模块 README）。
#pragma once
#include <cstdint>

namespace sf {

enum RangeId {
	kR_Register,           // FGameSyncManager::Register        虚表槽 0（挂钩）
	kR_Unregister,         // FGameSyncManager::Unregister      虚表槽 1（挂钩）
	kR_Erase,              // eastl hashtable::erase(const_iterator)
	kR_DoInsertKey,        // eastl hashtable::DoInsertKey(true_type, key)
	kR_IndexOperator,      // operator[]（原版"ID 冲突"日志路径）
	kR_DoRehash,           // eastl hashtable::DoRehash(n)          （直调）
	kR_GetRehashRequired,  // eastl prime_rehash_policy::GetRehashRequired （直调）
	kR_Alloc,              // operator new[](size, name, flags, dbg, file, line) （直调）
	kR_Free,               // allocator::deallocate(p, n) -> free(p)          （直调）
	kR_Ctor,               // FGameSyncManager::FGameSyncManager（确认表布局）
	kR_PrimeTable,         // eastl gPrimeNumberArray[256]（数据）
	kRangeCount
};

struct RangeRef { const char* name; uint32_t rva; uint32_t len; uint64_t fnv; };
struct ExeTargets { const char* exe; RangeRef r[kRangeCount]; uint32_t vtable; };

static const ExeTargets kTargetsDX12 = { "CivilizationVI_DX12.exe", {
	{ "Register", 0x7f77c0, 0xaae, 0x39d08a4753c1e015ull },
	{ "Unregister", 0x7f9200, 0xac6, 0xcac9b355e662ee26ull },
	{ "Erase", 0x7f9e20, 0x97, 0xb85caf6a20c4d442ull },
	{ "DoInsertKey", 0x7f2f30, 0x127, 0x4d990795a6503685ull },
	{ "IndexOperator", 0x7f2200, 0x72, 0x9448fa22efeb7839ull },
	{ "DoRehash", 0x7f3160, 0x103, 0x57a1dce829df5cedull },
	{ "GetRehashRequired", 0xea2520, 0x1db, 0x1a38ecd48b5174caull },
	{ "Alloc", 0xea1dd0, 0x1d, 0xdfeea8ea30b1a2edull },
	{ "Free", 0x267cd0, 0x8, 0x0cfca63a65d66eddull },
	{ "Ctor", 0x7f1d50, 0xe3, 0x322fdfcec995d955ull },
	{ "PrimeTable", 0x11395f0, 0x400, 0x68bdc6063ad25103ull },
}, 0x104eaf8 };

static const ExeTargets kTargetsDX11 = { "CivilizationVI.exe", {
	{ "Register", 0x7f65b0, 0xaae, 0x15b0dccc7859772bull },
	{ "Unregister", 0x7f7ff0, 0xac6, 0xaefd840dcea53fc2ull },
	{ "Erase", 0x7f8c10, 0x97, 0xae14406e8900e6f8ull },
	{ "DoInsertKey", 0x7f1d30, 0x127, 0xbe73c22a6fa1c66aull },
	{ "IndexOperator", 0x7f1000, 0x72, 0x9448fa22efeb7839ull },
	{ "DoRehash", 0x7f9ac0, 0x103, 0xff84edcbf8e8d6f5ull },
	{ "GetRehashRequired", 0xe94770, 0x1db, 0x5d4108449569bc7bull },
	{ "Alloc", 0xe94030, 0x1d, 0x6bece56d0f957331ull },
	{ "Free", 0x648b70, 0x8, 0x5373d7b52a70823cull },
	{ "Ctor", 0x7f0b50, 0xe3, 0xff7ccf819003d4d2ull },
	{ "PrimeTable", 0x1128740, 0x400, 0x68bdc6063ad25103ull },
}, 0x103f5b8 };

}  // namespace sf
