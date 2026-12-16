// SyncArchiveIndex_Core.h —— 与游戏无关的部分：同步表的内存布局、旁路索引、快速注册/注销路径。
// 游戏自己的辅助函数经函数指针（sf::Helpers）调用，所以离线测试能拿同一份代码去跑原版函数的忠实模型。
//
// 表的布局（FGameSyncManager+0x10 是一个 32 位 size_type 的 eastl::hash_map<uint64_t, FAutoArchive*>）：
//   +0x08 Node** buckets   桶数组共 nBuckets+1 项，最后一项是 -1 哨兵
//   +0x10 uint32 nBuckets  +0x14 uint32 nElements
//   +0x18 prime_rehash_policy { float maxLoad; float growth; uint32 nextResize; }
//   +0x24 allocator（只把它的地址传给 deallocate）
// Node = { uint64 key; FAutoArchive* value; Node* next; }（0x18 字节）。所有哈希点的桶号都是
// (uint32)key % nBuckets；插入把新节点挂在桶链表头。
//
// 与原版相比本文件改了什么：表本身一点没改。只是旁边多维护一份 key -> {节点, 前驱}，让插入时的
// 查重和删除时的找前驱不再遍历桶链；对表的每一次写入、对游戏分配器 / 扩容策略 / rehash 的每一次调用，
// 以及它们的顺序和参数，都和原版一致。
//
// 移植自 github.com/bingyang1132/civ6-performance（MIT）plugins/SyncFix/src/SyncFixCore.h；
// 逻辑原样，只删掉了 ini 解析和插件自带的日志文件（本工程统一写 Loader 日志）。
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace sf {

// ---------------- 诊断参数 ----------------
// 本工程的模块是固定行为、没有运行时开关；这几个值等于原插件发行版 ini 的默认值，只在离线测试里改。
struct Config {
	long long verify = 0;            // Verify=N：前 N 次操作额外用原版的链表遍历交叉核对
	bool audit = true;               // Audit：每一波操作开始时把整张表和索引全量比对一次
	long long burstGapMs = 2000;     // BurstGapMs：空闲多久算一波结束（每波一行日志）
};

inline uint64_t Fnv1a64(const void* p, size_t n) {
	const unsigned char* b = static_cast<const unsigned char*>(p);
	uint64_t h = 0xcbf29ce484222325ull;
	for (size_t i = 0; i < n; ++i) {
		h ^= b[i];
		h *= 0x100000001b3ull;
	}
	return h;
}

// ---------------- 游戏的表 ----------------
struct Node {
	uint64_t key;
	void* value;     // FAutoArchive*
	Node* next;
};
struct RehashPair {  // GetRehashRequired 写出的 eastl::pair<bool, uint32_t>（+0 字节，+4 双字）
	uint8_t first;
	uint8_t pad[3];
	uint32_t second;
};
struct Table {
	void* unk0;          // +0x00 我们复现的代码都不用
	Node** buckets;      // +0x08
	uint32_t nBuckets;   // +0x10
	uint32_t nElements;  // +0x14
	float maxLoad;       // +0x18 prime_rehash_policy（它的地址就是 GetRehashRequired 的 this）
	float growth;        // +0x1c
	uint32_t nextResize; // +0x20
	uint32_t allocator;  // +0x24 eastl 分配器（地址传给 deallocate）
};
static_assert(sizeof(Node) == 0x18 && offsetof(Node, next) == 0x10, "node layout");
static_assert(offsetof(Table, buckets) == 0x08 && offsetof(Table, nBuckets) == 0x10 && offsetof(Table, nElements) == 0x14 &&
		offsetof(Table, maxLoad) == 0x18 && offsetof(Table, nextResize) == 0x20 && offsetof(Table, allocator) == 0x24,
		"table layout");
static_assert(sizeof(RehashPair) == 8 && offsetof(RehashPair, second) == 4, "pair layout");

const size_t kOffTableInManager = 0x10;  // FGameSyncManager + 0x10
const size_t kOffArchiveId = 0x58;       // FAutoArchive: uint64 id（DX12 Register 0x7f77f7 / Unregister 0x7f9251）
const size_t kOffArchiveFlag = 0x48;     // FAutoArchive: "已注册" 字节（DX12 Unregister 0x7f9221）

// 快速路径要调用的游戏函数，参数表与原版 DoInsertKey / Erase 调用时完全一致。
typedef RehashPair*(__fastcall* FnGetRehash)(void* policy, RehashPair* out, uint32_t nBuckets, uint32_t nElements, uint32_t nAdd);
typedef void*(__fastcall* FnAlloc)(size_t size, const char* name, int flags, unsigned debugFlags, const char* file, int line);
typedef void(__fastcall* FnRehash)(Table* t, uint32_t newBucketCount);
typedef void(__fastcall* FnFree)(void* allocator, void* p, size_t n);
struct Helpers {
	FnGetRehash getRehash = nullptr;
	FnAlloc alloc = nullptr;
	FnRehash rehash = nullptr;
	FnFree free = nullptr;
};

struct KeyHash {
	size_t operator()(uint64_t k) const {
		k ^= k >> 33;
		k *= 0xff51afd7ed558ccdull;
		k ^= k >> 33;
		k *= 0xc4ceb9fe1a85ec53ull;
		k ^= k >> 33;
		return static_cast<size_t>(k);
	}
};

enum class Op { Done, Slow, Inconsistent };

struct OpInfo {
	uint32_t chainBefore = 0;   // 操作前该 key 所在桶的链长
	bool inserted = false;      // 注册：挂上了一个新节点
	bool already = false;       // 注册：key 已在表里且是同一个 archive（原版：什么都不做，返回 1）
	bool rehashed = false;      // 注册：GetRehashRequired 要求扩容
};

// 原版查找，和游戏里每一处内联的 find 一样：遍历 (uint32)key % n 号桶，比较完整 key。只读。
// 只给 Verify 和 Audit 用。
inline Node* VanillaFind(const Table* t, uint64_t key, Node** pred, uint32_t* position) {
	const uint32_t b = static_cast<uint32_t>(key) % t->nBuckets;
	Node* prev = nullptr;
	uint32_t pos = 0;
	for (Node* x = t->buckets[b]; x; prev = x, x = x->next, ++pos) {
		if (x->key == key) {
			if (pred) *pred = prev;
			if (position) *position = pos;
			return x;
		}
	}
	if (pred) *pred = nullptr;
	if (position) *position = pos;
	return nullptr;
}

class Index {
public:
	struct Entry {
		Node* node;
		Node* prev;
	};

	bool Valid() const { return valid_; }
	size_t Size() const { return map_.size(); }
	void Invalidate() {
		valid_ = false;
		map_.clear();
		chain_.clear();
		t_ = nullptr;
	}
	// 索引描述的是"我们上一次操作之后"的这张表。
	bool Matches(const Table* t) const {
		return valid_ && t == t_ && t->buckets == buckets_ && t->nBuckets == nBuckets_ && t->nElements == nElements_ &&
				map_.size() == nElements_;
	}

	// 遍历整张表重建索引。表不是一张一致的唯一键表时返回 false（索引保持无效，原因写进 *why）：
	// 节点在错误的桶里、key 重复、节点数多于 nElements（顺带抓环）或少于 nElements。
	bool Rebuild(Table* t, std::string* why) {
		Invalidate();
		if (!t->buckets || t->nBuckets == 0) {
			if (why) *why = "no bucket array";
			return false;
		}
		map_.reserve(static_cast<size_t>(t->nElements) + 1024);
		uint64_t count = 0;
		char msg[160];
		for (uint32_t b = 0; b < t->nBuckets; ++b) {
			Node* prev = nullptr;
			uint32_t len = 0;
			for (Node* x = t->buckets[b]; x; prev = x, x = x->next) {
				if (++count > t->nElements) {
					snprintf(msg, sizeof msg, "more nodes than nElements=%u (cycle?)", t->nElements);
					if (why) *why = msg;
					Invalidate();
					return false;
				}
				if (static_cast<uint32_t>(x->key) % t->nBuckets != b) {
					snprintf(msg, sizeof msg, "key 0x%016llx found in bucket %u, expected %u", static_cast<unsigned long long>(x->key),
							b, static_cast<uint32_t>(x->key) % t->nBuckets);
					if (why) *why = msg;
					Invalidate();
					return false;
				}
				if (!map_.emplace(x->key, Entry{x, prev}).second) {
					snprintf(msg, sizeof msg, "duplicate key 0x%016llx", static_cast<unsigned long long>(x->key));
					if (why) *why = msg;
					Invalidate();
					return false;
				}
				++len;
			}
			if (len) chain_[b] = len;
		}
		if (count != t->nElements) {
			snprintf(msg, sizeof msg, "%llu nodes but nElements=%u", static_cast<unsigned long long>(count), t->nElements);
			if (why) *why = msg;
			Invalidate();
			return false;
		}
		valid_ = true;
		Snap(t);
		++rebuilds_;
		return true;
	}

	// 实际表与索引的全量比对。对表只读。
	bool Audit(const Table* t, std::string* why) const {
		char msg[200];
		if (!Matches(t)) {
			snprintf(msg, sizeof msg, "fingerprint differs (buckets %p/%p n %u/%u count %u/%u index %zu)", static_cast<void*>(t->buckets),
					static_cast<void*>(buckets_), t->nBuckets, nBuckets_, t->nElements, nElements_, map_.size());
			if (why) *why = msg;
			return false;
		}
		uint64_t count = 0;
		for (uint32_t b = 0; b < t->nBuckets; ++b) {
			Node* prev = nullptr;
			uint32_t len = 0;
			for (Node* x = t->buckets[b]; x; prev = x, x = x->next) {
				if (++count > t->nElements) {
					if (why) *why = "more nodes than nElements";
					return false;
				}
				auto it = map_.find(x->key);
				if (it == map_.end() || it->second.node != x || it->second.prev != prev) {
					snprintf(msg, sizeof msg, "key 0x%016llx: index %s", static_cast<unsigned long long>(x->key),
							it == map_.end() ? "missing" : (it->second.node != x ? "other node" : "other predecessor"));
					if (why) *why = msg;
					return false;
				}
				++len;
			}
			auto c = chain_.find(b);
			if ((c == chain_.end() ? 0u : c->second) != len) {
				snprintf(msg, sizeof msg, "bucket %u: chain length %u, index %u", b, len, c == chain_.end() ? 0u : c->second);
				if (why) *why = msg;
				return false;
			}
		}
		if (count != t->nElements) {
			if (why) *why = "node count differs from nElements";
			return false;
		}
		return true;
	}

	// ---- Register(mgr, archive)，archive 的 id != 0 ----
	// 原版（DX12 0x7f79c9..0x7f826e）：find(id)；不在表里 -> DoInsertKey({id, 0}) 后 node.value = archive，
	// 返回 1；在表里且 value == archive -> node.value = archive（等于没动），返回 1；在表里但是别的
	// archive -> 打 "AutoArchive ID Collision!" 日志、返回 0（交给原函数：Op::Slow）。
	// Op::Inconsistent：索引与表对不上；此时什么都没改。
	Op Register(Table* t, uint64_t key, void* archive, const Helpers& h, bool* ret, OpInfo* info) {
		auto it = map_.find(key);
		const uint32_t k32 = static_cast<uint32_t>(key);
		uint32_t b = k32 % t->nBuckets;
		info->chainBefore = ChainLen(b);
		if (it != map_.end()) {
			Node* x = it->second.node;
			if (x->key != key) return Op::Inconsistent;
			if (x->value != archive) return Op::Slow;
			info->already = true;
			*ret = true;
			return Op::Done;
		}
		Node* head = t->buckets[b];
		if (head) {   // 我们没看到的插入一定落在桶头
			auto hi = map_.find(head->key);
			if (hi == map_.end() || hi->second.node != head || hi->second.prev != nullptr) return Op::Inconsistent;
		} else if (info->chainBefore != 0) {
			return Op::Inconsistent;
		}
		// ---- 原版 DoInsertKey（DX12 0x7f2f83..0x7f3019），同样的调用、同样的顺序 ----
		RehashPair rp;
		rp.first = 0;
		rp.second = 0;
		h.getRehash(&t->maxLoad, &rp, t->nBuckets, t->nElements, 1);
		Node* nn = static_cast<Node*>(h.alloc(0x18, nullptr, 0, 0, nullptr, 0));
		if (nn) {
			nn->key = key;           // 0x7f2fce 拷贝的 {key, value}（此路径上 value = rsi = 0）
			nn->value = nullptr;
		}
		*reinterpret_cast<Node* volatile*>(&nn->next) = nullptr;   // 0x7f2fd5（原版对空节点也照写）
		if (rp.first) {
			b = k32 % rp.second;
			h.rehash(t, rp.second);
			info->rehashed = true;
		}
		nn->next = t->buckets[b];
		t->buckets[b] = nn;
		++t->nElements;
		nn->value = archive;         // Register 0x7f8266
		info->inserted = true;
		*ret = true;
		// ---- 索引 ----
		if (info->rehashed) {
			std::string why;
			if (!Rebuild(t, &why)) lastError_ = "rebuild after rehash: " + why;
		} else {
			Node* old = nn->next;
			map_.emplace(key, Entry{nn, nullptr});
			if (old) map_[old->key].prev = nn;
			++chain_[b];
			Snap(t);
		}
		return Op::Done;
	}

	// ---- Unregister(mgr, archive)，archive 非空、已注册字节 != 0、id != 0 ----
	// 原版（DX12 0x7f9425..0x7f96ac）：find(id)；在表里且 value == archive -> Erase（0x7f9e20：从桶链摘下，
	// deallocate(node, 0x18)，--nElements）；否则打一行日志、别的什么都不做（Op::Slow，交给原函数）。
	Op Unregister(Table* t, uint64_t key, void* archive, const Helpers& h, OpInfo* info) {
		auto it = map_.find(key);
		const uint32_t b = static_cast<uint32_t>(key) % t->nBuckets;
		info->chainBefore = ChainLen(b);
		if (it == map_.end()) return Op::Slow;
		Node* x = it->second.node;
		if (x->key != key) return Op::Inconsistent;
		if (x->value != archive) return Op::Slow;
		Node* p = it->second.prev;
		if (p ? p->next != x : t->buckets[b] != x) return Op::Inconsistent;
		Node* nx = x->next;
		Entry* ne = nullptr;
		if (nx) {
			auto ni = map_.find(nx->key);
			if (ni == map_.end() || ni->second.node != nx || ni->second.prev != x) return Op::Inconsistent;
			ne = &ni->second;
		}
		// ---- 原版 Erase（DX12 0x7f9e64..0x7f9ea6）----
		if (!p) t->buckets[b] = nx;  // 桶头就是该节点：*bucket = node->next
		else p->next = nx;           // pred->next = node->next
		h.free(&t->allocator, x, 0x18);
		--t->nElements;
		// ---- 索引 ----
		if (ne) ne->prev = p;
		map_.erase(it);
		auto c = chain_.find(b);
		if (c != chain_.end() && --c->second == 0) chain_.erase(c);
		Snap(t);
		return Op::Done;
	}

	uint32_t ChainLen(uint32_t b) const {
		auto c = chain_.find(b);
		return c == chain_.end() ? 0u : c->second;
	}
	// 最长链与非空桶数（统计用；只读索引数据）。
	void ChainStats(uint32_t* longest, uint32_t* longestBucket, size_t* nonEmpty) const {
		uint32_t m = 0, mb = 0;
		for (const auto& kv : chain_)
			if (kv.second > m || (kv.second == m && kv.first < mb)) {
				m = kv.second;
				mb = kv.first;
			}
		*longest = m;
		*longestBucket = mb;
		*nonEmpty = chain_.size();
	}
	long long Rebuilds() const { return rebuilds_; }
	const std::string& LastError() const { return lastError_; }
	void ClearLastError() { lastError_.clear(); }
	const Entry* Find(uint64_t key) const {
		auto it = map_.find(key);
		return it == map_.end() ? nullptr : &it->second;
	}

private:
	void Snap(const Table* t) {
		t_ = t;
		buckets_ = t->buckets;
		nBuckets_ = t->nBuckets;
		nElements_ = t->nElements;
	}
	bool valid_ = false;
	const Table* t_ = nullptr;
	Node** buckets_ = nullptr;
	uint32_t nBuckets_ = 0;
	uint32_t nElements_ = 0;
	std::unordered_map<uint64_t, Entry, KeyHash> map_;
	std::unordered_map<uint32_t, uint32_t> chain_;
	long long rebuilds_ = 0;
	std::string lastError_;
};

// ---------------- 每一波操作的统计 ----------------
struct Burst {
	long long regCalls = 0, regInserted = 0, regAlready = 0, regOriginal = 0;
	long long unregCalls = 0, unregErased = 0, unregOriginal = 0;
	long long rehashes = 0, rebuilds = 0, verified = 0, mismatches = 0;
	long long insChainSum = 0;   // 插入时看到的链长之和（原版每次插入要走 3 遍链）
	long long delChainSum = 0;   // 删除时看到的链长之和（原版走到该节点 2 遍）
	long long delPosSum = 0;     // Verify 模式：被删节点的精确位置
	long long delPosCount = 0;
	long long ticks = 0;         // 我们的 detour 里花掉的 QPC 计数（含调原函数）
	long long firstQpc = 0, lastQpc = 0;
	uint32_t maxChainSeen = 0;
	bool Any() const { return regCalls || unregCalls; }
};

}  // namespace sf
