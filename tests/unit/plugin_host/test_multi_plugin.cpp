/**
 * @file test_multi_plugin.cpp
 * @brief W6.7: several plugins coexist in one context and route by id.
 */
#include <srsp/core_api.h>

#include <cstring>
#include <string>

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>

namespace {

srsp_status call(srsp_context* ctx, const char* plugin, const char* method, std::string* payload,
                 srsp_error* err) {
  srsp_buffer response{};
  const srsp_status status = srsp_plugin_call(ctx, srsp_str{plugin, std::strlen(plugin)},
                                              srsp_str{method, std::strlen(method)},
                                              srsp_bytes{nullptr, 0}, &response, err);
  if (status == SRSP_OK && payload != nullptr && response.data != nullptr) {
    payload->assign(reinterpret_cast<const char*>(response.data),
                    static_cast<std::size_t>(response.size));
  }
  srsp_buffer_release(ctx, &response);
  return status;
}

}  // namespace

TEST_CASE("two plugins load and route independently", "[multi_plugin]") {
  const char* hello = std::getenv("SRSP_TEST_PLUGIN");
  const char* second = std::getenv("SRSP_TEST_PLUGIN2");
  REQUIRE(hello != nullptr);
  REQUIRE(second != nullptr);

  srsp_context_config config{};
  config.struct_size = sizeof(srsp_context_config);
  srsp_context* ctx = nullptr;
  srsp_error err{};
  REQUIRE(srsp_context_create(&config, &ctx, &err) == SRSP_OK);

  REQUIRE(srsp_load_plugin(ctx, srsp_str{hello, std::strlen(hello)}, &err) == SRSP_OK);
  REQUIRE(srsp_load_plugin(ctx, srsp_str{second, std::strlen(second)}, &err) == SRSP_OK);

  std::string payload;
  CHECK(call(ctx, "org.srsp.examples.hello", "core.ping", &payload, &err) == SRSP_OK);
  CHECK(payload.find("\"ok\"") != std::string::npos);
  payload.clear();
  CHECK(call(ctx, "org.srsp.examples.second", "core.ping", &payload, &err) == SRSP_OK);
  CHECK(payload.find("\"second\":true") != std::string::npos);

  payload.clear();
  CHECK(call(ctx, "org.srsp.missing", "core.ping", &payload, &err) == SRSP_E_NOT_FOUND);

  CHECK(srsp_load_plugin(ctx, srsp_str{hello, std::strlen(hello)}, &err) == SRSP_E_INVALID_STATE);

  srsp_buffer identity{};
  REQUIRE(srsp_plugin_identity(ctx, &identity, &err) == SRSP_OK);
  const std::string text(reinterpret_cast<const char*>(identity.data),
                         static_cast<std::size_t>(identity.size));
  CHECK(text.find("org.srsp.examples.hello") == 0u);
  srsp_buffer_release(ctx, &identity);

  REQUIRE(srsp_unload_plugin(ctx, &err) == SRSP_OK);
  CHECK(call(ctx, "", "core.ping", &payload, &err) == SRSP_E_NOT_READY);

  REQUIRE(srsp_load_plugin(ctx, srsp_str{hello, std::strlen(hello)}, &err) == SRSP_OK);
  CHECK(call(ctx, "org.srsp.examples.hello", "core.ping", &payload, &err) == SRSP_OK);
  srsp_context_destroy(ctx);
}
TEST_CASE("a failing plugin does not disturb the loaded ones", "[multi_plugin]") {
  const char* hello = std::getenv("SRSP_TEST_PLUGIN");
  const char* second = std::getenv("SRSP_TEST_PLUGIN2");
  const char* failing = std::getenv("SRSP_TEST_PLUGIN3");
  REQUIRE(hello != nullptr);
  REQUIRE(second != nullptr);
  REQUIRE(failing != nullptr);

  srsp_context_config config{};
  config.struct_size = sizeof(srsp_context_config);
  srsp_context* ctx = nullptr;
  srsp_error err{};
  REQUIRE(srsp_context_create(&config, &ctx, &err) == SRSP_OK);
  REQUIRE(srsp_load_plugin(ctx, srsp_str{hello, std::strlen(hello)}, &err) == SRSP_OK);

  // The failing plugin is rejected after its load, and the first stays usable.
  CHECK(srsp_load_plugin(ctx, srsp_str{failing, std::strlen(failing)}, &err) != SRSP_OK);
  std::string payload;
  CHECK(call(ctx, "org.srsp.examples.hello", "core.ping", &payload, &err) == SRSP_OK);

  // A second healthy plugin still loads after the failure.
  REQUIRE(srsp_load_plugin(ctx, srsp_str{second, std::strlen(second)}, &err) == SRSP_OK);
  payload.clear();
  CHECK(call(ctx, "org.srsp.examples.second", "core.ping", &payload, &err) == SRSP_OK);
  CHECK(payload.find("\"second\":true") != std::string::npos);

  REQUIRE(srsp_unload_plugin(ctx, &err) == SRSP_OK);
  srsp_context_destroy(ctx);
}
TEST_CASE("the pinned load rejects unpinned or mismatched plugins", "[multi_plugin][pin]") {
  const char* hello = std::getenv("SRSP_TEST_PLUGIN");
  const char* ok_lock = std::getenv("SRSP_TEST_PIN_OK");
  const char* old_lock = std::getenv("SRSP_TEST_PIN_BAD");
  REQUIRE(hello != nullptr);
  REQUIRE(ok_lock != nullptr);
  REQUIRE(old_lock != nullptr);
  srsp_context_config config{};
  config.struct_size = sizeof(srsp_context_config);
  srsp_context* ctx = nullptr;
  srsp_error err{};
  REQUIRE(srsp_context_create(&config, &ctx, &err) == SRSP_OK);

  const srsp_str library{hello, std::strlen(hello)};
  const srsp_str bad{old_lock, std::strlen(old_lock)};
  CHECK(srsp_load_plugin_pinned(ctx, library, bad, &err) == SRSP_E_VERSION_MISMATCH);
  srsp_buffer response{};
  const srsp_str method{"core.ping", 9};
  CHECK(srsp_plugin_call(ctx, srsp_str{}, method, srsp_bytes{}, &response, &err) ==
        SRSP_E_NOT_READY);

  const srsp_str good{ok_lock, std::strlen(ok_lock)};
  REQUIRE(srsp_load_plugin_pinned(ctx, library, good, &err) == SRSP_OK);
  const char* id = "org.srsp.examples.hello";
  REQUIRE(srsp_plugin_call(ctx, srsp_str{id, std::strlen(id)}, method, srsp_bytes{}, &response,
                           &err) == SRSP_OK);
  srsp_buffer_release(ctx, &response);
  srsp_context_destroy(ctx);
}