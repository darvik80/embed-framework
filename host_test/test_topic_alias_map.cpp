/// Host Unity tests for the MQTT 5 outbound topic alias table.

#include "unity.h"

#include "embed_mqtt/topic_alias_map.hpp"

extern "C" {

void setUp(void) {}
void tearDown(void) {}

void test_assign_registers_then_reuses_alias(void)
{
    embed::TopicAliasMap<4, 64> map;
    const char* topic = "iot/v1/home/esp32-s3/up/telemetry/data";

    auto first = map.assign(topic);
    TEST_ASSERT_EQUAL_UINT16(1, first.alias);
    TEST_ASSERT_TRUE(first.registerAlias);
    TEST_ASSERT_TRUE(map.commit(first.alias));
    TEST_ASSERT_EQUAL_UINT32(1, static_cast<unsigned>(map.size()));

    auto again = map.assign(topic);
    TEST_ASSERT_EQUAL_UINT16(1, again.alias);
    TEST_ASSERT_FALSE(again.registerAlias);
    TEST_ASSERT_EQUAL_UINT32(1, static_cast<unsigned>(map.size()));
}

void test_failed_registration_reuses_same_alias(void)
{
    embed::TopicAliasMap<4, 64> map;
    const char* topic = "iot/v1/a/b/up/status";
    auto first = map.assign(topic);
    TEST_ASSERT_EQUAL_UINT16(1, first.alias);
    TEST_ASSERT_TRUE(first.registerAlias);
    // Registration PUBLISH failed: no commit, so a retry re-registers.
    auto retry = map.assign(topic);
    TEST_ASSERT_EQUAL_UINT16(1, retry.alias);
    TEST_ASSERT_TRUE(retry.registerAlias);
    TEST_ASSERT_TRUE(map.commit(retry.alias));

    auto reused = map.assign(topic);
    TEST_ASSERT_EQUAL_UINT16(1, reused.alias);
    TEST_ASSERT_FALSE(reused.registerAlias);
    TEST_ASSERT_EQUAL_UINT32(1, static_cast<unsigned>(map.size()));
}

void test_table_fills_up(void)
{
    embed::TopicAliasMap<2, 64> map;
    auto a = map.assign("iot/v1/p/d/up/telemetry/data");
    auto b = map.assign("iot/v1/p/d/up/status");
    TEST_ASSERT_EQUAL_UINT16(1, a.alias);
    TEST_ASSERT_EQUAL_UINT16(2, b.alias);
    TEST_ASSERT_TRUE(map.commit(a.alias));
    TEST_ASSERT_TRUE(map.commit(b.alias));
    TEST_ASSERT_EQUAL_UINT32(2, static_cast<unsigned>(map.size()));

    auto c = map.assign("iot/v1/p/d/up/ota/progress");
    TEST_ASSERT_EQUAL_UINT16(0, c.alias);
    TEST_ASSERT_FALSE(c.registerAlias);
}

void test_reject_drops_unregistered_slots(void)
{
    embed::TopicAliasMap<4, 64> map;
    auto a = map.assign("iot/v1/p/d/up/telemetry/data");
    TEST_ASSERT_TRUE(map.commit(a.alias));
    auto b = map.assign("iot/v1/p/d/up/status");
    map.reject(b.alias);

    TEST_ASSERT_TRUE(map.exhausted());
    TEST_ASSERT_EQUAL_UINT32(1, static_cast<unsigned>(map.size()));
    TEST_ASSERT_EQUAL_UINT16(0, map.assign("iot/v1/p/d/up/ota/progress").alias);

    auto reused = map.assign("iot/v1/p/d/up/telemetry/data");
    TEST_ASSERT_EQUAL_UINT16(a.alias, reused.alias);
    TEST_ASSERT_FALSE(reused.registerAlias);
}

void test_reset_restarts_numbering(void)
{
    embed::TopicAliasMap<4, 64> map;
    auto a = map.assign("iot/v1/p/d/up/telemetry/data");
    TEST_ASSERT_TRUE(map.commit(a.alias));
    map.reject(a.alias);

    map.reset();
    TEST_ASSERT_EQUAL_UINT32(0, static_cast<unsigned>(map.size()));
    TEST_ASSERT_FALSE(map.exhausted());

    auto again = map.assign("iot/v1/p/d/up/telemetry/data");
    TEST_ASSERT_EQUAL_UINT16(1, again.alias);
    TEST_ASSERT_TRUE(again.registerAlias);
}

void test_oversized_and_empty_topics_are_not_aliased(void)
{
    embed::TopicAliasMap<4, 16> map;
    TEST_ASSERT_EQUAL_UINT16(0, map.assign("iot/v1/too/long/topic").alias);
    TEST_ASSERT_EQUAL_UINT16(0, map.assign("").alias);
    TEST_ASSERT_EQUAL_UINT16(0, map.assign(nullptr).alias);
    TEST_ASSERT_EQUAL_UINT32(0, static_cast<unsigned>(map.size()));
}

} // extern "C"

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_assign_registers_then_reuses_alias);
    RUN_TEST(test_failed_registration_reuses_same_alias);
    RUN_TEST(test_table_fills_up);
    RUN_TEST(test_reject_drops_unregistered_slots);
    RUN_TEST(test_reset_restarts_numbering);
    RUN_TEST(test_oversized_and_empty_topics_are_not_aliased);
    return UNITY_END();
}
