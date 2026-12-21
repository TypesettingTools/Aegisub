#include "../../src/block_cache.h"

#include <main.h>

#include <memory>

namespace {
struct TestBlockFactory {
	using BlockType = std::unique_ptr<int>;
	size_t block_size = 10;

	BlockType ProduceBlock(size_t i) const {
		return std::make_unique<int>(static_cast<int>(i));
	}

	size_t GetBlockSize() const {
		return block_size;
	}
};
}

TEST(block_cache, age_evicts_lru_until_within_limit) {
	DataBlockCache<int, 0, TestBlockFactory> cache(8, TestBlockFactory{10});

	// Populate macroblocks 0..3 so age order (MRU -> LRU) is [3, 2, 1, 0].
	for (size_t i = 0; i < 4; ++i) {
		bool created = false;
		EXPECT_EQ(cache.Get(i, &created), static_cast<int>(i));
		EXPECT_TRUE(created);
	}

	// Evict down to 10 bytes: blocks 0, 1, 2 must be evicted in LRU order,
	// leaving only the most recently used block (3).
	cache.Age(10);

	// Check block 3 first so it isn't affected by re-inserting 0..2.
	bool created = true;
	EXPECT_EQ(cache.Get(3, &created), 3);
	EXPECT_FALSE(created);

	for (size_t i = 0; i < 3; ++i) {
		created = false;
		EXPECT_EQ(cache.Get(i, &created), static_cast<int>(i));
		EXPECT_TRUE(created);
	}
}

TEST(block_cache, age_evicts_all_when_limit_smaller_than_single_block) {
	// 3 macroblocks with max_size < single block size previously triggered UB
	// by decrementing age.begin() via reverse_iterator after erasing in-loop.
	DataBlockCache<int, 0, TestBlockFactory> cache(8, TestBlockFactory{10});
	for (size_t i = 0; i < 3; ++i)
		cache.Get(i);

	cache.Age(1);

	for (size_t i = 0; i < 3; ++i) {
		bool created = false;
		EXPECT_EQ(cache.Get(i, &created), static_cast<int>(i));
		EXPECT_TRUE(created);
	}
}

TEST(block_cache, age_respects_recent_access_order) {
	DataBlockCache<int, 0, TestBlockFactory> cache(8, TestBlockFactory{10});
	for (size_t i = 0; i < 4; ++i)
		cache.Get(i);

	// Touch block 0 so MRU -> LRU becomes [0, 3, 2, 1].
	bool created = true;
	EXPECT_EQ(cache.Get(0, &created), 0);
	EXPECT_FALSE(created);

	// Keep 20 bytes (blocks 0 and 3); evict 1 and 2.
	cache.Age(20);

	EXPECT_EQ(cache.Get(0, &created), 0);
	EXPECT_FALSE(created);
	EXPECT_EQ(cache.Get(3, &created), 3);
	EXPECT_FALSE(created);

	EXPECT_EQ(cache.Get(1, &created), 1);
	EXPECT_TRUE(created);
	EXPECT_EQ(cache.Get(2, &created), 2);
	EXPECT_TRUE(created);
}

TEST(block_cache, age_zero_flushes_everything) {
	DataBlockCache<int, 1, TestBlockFactory> cache(8, TestBlockFactory{10});
	cache.Get(0);
	cache.Get(1);
	cache.Get(4);

	cache.Age(0);

	for (size_t i : {size_t{0}, size_t{1}, size_t{4}}) {
		bool created = false;
		EXPECT_EQ(cache.Get(i, &created), static_cast<int>(i));
		EXPECT_TRUE(created);
	}
}
