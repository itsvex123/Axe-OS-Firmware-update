#include "unity.h"
#include "mining_target.h"
#include <string.h>
#include <math.h>
TEST_CASE("Exact 256-bit targets and extranonce boundaries", "[mining_target]")
{
    uint8_t a[32], b[32];
    TEST_ASSERT_TRUE(mining_target_from_difficulty(1.0, a));
    TEST_ASSERT_TRUE(mining_target_from_compact(0x1d00ffff, b));
    TEST_ASSERT_EQUAL_MEMORY(a,b,32);
    TEST_ASSERT_TRUE(mining_hash_meets_target(a,b));
    a[0] = 1; TEST_ASSERT_FALSE(mining_hash_meets_target(a,b));
    TEST_ASSERT_FALSE(mining_target_from_difficulty(NAN,a));
    TEST_ASSERT_FALSE(mining_target_from_difficulty(0,a));
    TEST_ASSERT_FALSE(mining_target_from_compact(0x2300ffff,a));
    TEST_ASSERT_FALSE(mining_target_from_compact(0x1d80ffff,a));
    uint64_t value = 255; TEST_ASSERT_FALSE(mining_extranonce_advance(&value,1));
    value=254; TEST_ASSERT_TRUE(mining_extranonce_advance(&value,1)); TEST_ASSERT_TRUE(value == 255);
}
