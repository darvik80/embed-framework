/// Host Unity tests for the capability catalog wire JSON.
///
/// The platform consumes list/status/reported.apps verbatim, so the shape is
/// pinned here: field names, ordering, and state names.

#include "unity.h"

#include "embed_applet/applet.hpp"
#include "embed_applet/capability.hpp"
#include "embed_applet/capability_registry.hpp"

#include "cJSON.h"

#include <cstring>
#include <string>

using namespace embed::applet;

namespace {

constexpr CapabilityDef kUart{"uart", Role::Normal, "1.0.0"};
constexpr CapabilityDef kLed{"led", Role::Normal, "1.0.0"};
constexpr CapabilityDef kLua{"lua", Role::Normal, "1.0.0"};
constexpr CapabilityDef kRpc{"rpc", Role::Normal, "1.0.0"};
constexpr CapabilityDef kGarland{"garland", Role::Normal, "1.0.1", "led"};
constexpr CapabilityDef kSpare{"spare", Role::Normal, "1.0.0", "led"};

constexpr const char* kSoftDeps[] = {"led", "iot", nullptr};
constexpr CapabilityDef kLuaSoft{"lua-soft", Role::Normal, "1.0.0", nullptr, kSoftDeps};

/// Test double for the live state that Runtime normally reads from services.
struct Live {
    const CapabilityDef* const* defs = nullptr;
    const State* states = nullptr;
    size_t count = 0;
};

CapabilityInfo liveInfo(const CapabilityDef& def, const void* ctx)
{
    const auto* live = static_cast<const Live*>(ctx);
    for (size_t i = 0; i < live->count; ++i) {
        if (std::strcmp(live->defs[i]->name, def.name) == 0) {
            const State s = live->states[i];
            return {s, s == State::Running ? static_cast<size_t>(1024) : static_cast<size_t>(0)};
        }
    }
    return {};
}

} // namespace

extern "C" {

void setUp(void) {}

void tearDown(void) {}

void test_add_rejects_duplicates_and_find_returns_def(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kUart));
    TEST_ASSERT_FALSE(reg.add(kUart));
    TEST_ASSERT_EQUAL_UINT32(1, static_cast<unsigned>(reg.size()));
    TEST_ASSERT_NOT_NULL(reg.find("uart"));
    TEST_ASSERT_NULL(reg.find("rpc"));
}

void test_list_json_shape(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kUart));
    TEST_ASSERT_TRUE(reg.add(kLed));

    const CapabilityDef* defs[] = {&kUart, &kLed};
    const State states[] = {State::Running, State::Stopped};
    const Live live{defs, states, 2};

    const std::string json = reg.listJson(&liveInfo, &live);
    cJSON* root = cJSON_Parse(json.c_str());
    TEST_ASSERT_NOT_NULL(root);

    const cJSON* applets = cJSON_GetObjectItemCaseSensitive(root, "applets");
    TEST_ASSERT_TRUE(cJSON_IsArray(applets));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(applets));

    const cJSON* first = cJSON_GetArrayItem(applets, 0);
    TEST_ASSERT_EQUAL_STRING("uart", cJSON_GetObjectItem(first, "name")->valuestring);
    TEST_ASSERT_EQUAL_STRING("builtin", cJSON_GetObjectItem(first, "kind")->valuestring);
    TEST_ASSERT_EQUAL_STRING("normal", cJSON_GetObjectItem(first, "role")->valuestring);
    TEST_ASSERT_EQUAL_STRING("enabled", cJSON_GetObjectItem(first, "state")->valuestring);
    TEST_ASSERT_EQUAL_INT(1024, cJSON_GetObjectItem(first, "ram")->valueint);
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItem(first, "refs")->valueint);
    TEST_ASSERT_EQUAL_STRING("1.0.0", cJSON_GetObjectItem(first, "version")->valuestring);

    const cJSON* second = cJSON_GetArrayItem(applets, 1);
    TEST_ASSERT_EQUAL_STRING("led", cJSON_GetObjectItem(second, "name")->valuestring);
    // Wire keeps the legacy enabled/disabled vocabulary.
    TEST_ASSERT_EQUAL_STRING("disabled", cJSON_GetObjectItem(second, "state")->valuestring);
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItem(second, "ram")->valueint);

    cJSON_Delete(root);
}

void test_status_and_apps_json_agree(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kUart));
    TEST_ASSERT_TRUE(reg.add(kLua));

    const CapabilityDef* defs[] = {&kUart, &kLua};
    const State states[] = {State::Running, State::Stopped};
    const Live live{defs, states, 2};

    const std::string statusJson = reg.statusJson(&liveInfo, &live);
    cJSON* status = cJSON_Parse(statusJson.c_str());
    TEST_ASSERT_NOT_NULL(status);
    const cJSON* apps = cJSON_GetObjectItem(status, "apps");
    TEST_ASSERT_TRUE(cJSON_IsObject(apps));
    TEST_ASSERT_EQUAL_STRING("enabled", cJSON_GetObjectItem(apps, "uart")->valuestring);
    TEST_ASSERT_EQUAL_STRING("disabled", cJSON_GetObjectItem(apps, "lua")->valuestring);
    cJSON_Delete(status);

    const std::string reportedJson = reg.appsJson(&liveInfo, &live);
    cJSON* reported = cJSON_Parse(reportedJson.c_str());
    TEST_ASSERT_NOT_NULL(reported);
    TEST_ASSERT_TRUE(cJSON_IsObject(reported));
    TEST_ASSERT_EQUAL_STRING("enabled", cJSON_GetObjectItem(reported, "uart")->valuestring);
    TEST_ASSERT_EQUAL_STRING("disabled", cJSON_GetObjectItem(reported, "lua")->valuestring);
    cJSON_Delete(reported);
}

void test_refs_count_running_dependents(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kLed));
    TEST_ASSERT_TRUE(reg.add(kGarland));
    TEST_ASSERT_TRUE(reg.add(kSpare));

    const CapabilityDef* defs[] = {&kLed, &kGarland, &kSpare};
    const State states[] = {State::Running, State::Running, State::Stopped};
    const Live live{defs, states, 3};

    TEST_ASSERT_EQUAL_UINT8(1, reg.refsOf("led", &liveInfo, &live));

    cJSON* root = cJSON_Parse(reg.listJson(&liveInfo, &live).c_str());
    TEST_ASSERT_NOT_NULL(root);
    const cJSON* first = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "applets"), 0);
    TEST_ASSERT_EQUAL_STRING("led", cJSON_GetObjectItem(first, "name")->valuestring);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetObjectItem(first, "refs")->valueint);
    cJSON_Delete(root);
}

void test_soft_depends_array(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kLuaSoft));

    const CapabilityDef* defs[] = {&kLuaSoft};
    const State states[] = {State::Stopped};
    const Live live{defs, states, 1};

    cJSON* root = cJSON_Parse(reg.listJson(&liveInfo, &live).c_str());
    TEST_ASSERT_NOT_NULL(root);
    const cJSON* item = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "applets"), 0);
    const cJSON* soft = cJSON_GetObjectItem(item, "softDepends");
    TEST_ASSERT_TRUE(cJSON_IsArray(soft));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetArraySize(soft));
    TEST_ASSERT_EQUAL_STRING("led", cJSON_GetArrayItem(soft, 0)->valuestring);
    TEST_ASSERT_EQUAL_STRING("iot", cJSON_GetArrayItem(soft, 1)->valuestring);
    cJSON_Delete(root);
}

void test_remove_drops_entry_and_keeps_order(void)
{
    CapabilityRegistry reg;
    TEST_ASSERT_TRUE(reg.add(kUart));
    TEST_ASSERT_TRUE(reg.add(kRpc));
    TEST_ASSERT_TRUE(reg.add(kLed));

    TEST_ASSERT_TRUE(reg.remove("rpc"));
    TEST_ASSERT_FALSE(reg.remove("rpc"));
    TEST_ASSERT_NULL(reg.find("rpc"));
    TEST_ASSERT_EQUAL_UINT32(2, static_cast<unsigned>(reg.size()));

    TEST_ASSERT_EQUAL_STRING("uart", reg.at(0)->name);
    TEST_ASSERT_EQUAL_STRING("led", reg.at(1)->name);
    TEST_ASSERT_NULL(reg.at(2));
}

void test_name_and_state_vocabulary(void)
{
    TEST_ASSERT_TRUE(isValidName("garland"));
    TEST_ASSERT_TRUE(isValidName("lua-1_2"));
    TEST_ASSERT_FALSE(isValidName(""));
    TEST_ASSERT_FALSE(isValidName("Uart"));
    TEST_ASSERT_FALSE(isValidName("abcdefghijklmnop")); // 16 chars > kMaxNameLen

    TEST_ASSERT_EQUAL_STRING("enabled", stateName(State::Running));
    TEST_ASSERT_EQUAL_STRING("disabled", stateName(State::Stopped));
    TEST_ASSERT_EQUAL_STRING("failed", stateName(State::Failed));
    TEST_ASSERT_EQUAL_STRING("core", roleName(Role::Core));
    TEST_ASSERT_EQUAL_STRING("transport", roleName(Role::Transport));
}

} // extern "C"

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_add_rejects_duplicates_and_find_returns_def);
    RUN_TEST(test_list_json_shape);
    RUN_TEST(test_status_and_apps_json_agree);
    RUN_TEST(test_refs_count_running_dependents);
    RUN_TEST(test_soft_depends_array);
    RUN_TEST(test_remove_drops_entry_and_keeps_order);
    RUN_TEST(test_name_and_state_vocabulary);
    return UNITY_END();
}
