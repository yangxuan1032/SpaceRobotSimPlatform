/**
 * @file core_api.cpp
 * @brief Implementation of the host-side C API (srsp/core_api.h).
 *
 * The context owns the plugin host, the fixed-step clock, the scheduler and
 * the diagnostics sink. All memory handed back to the caller is allocated with
 * the context allocator and freed by srsp_buffer_release.
 */
#include <srsp/core/diagnostics.hpp>
#include <srsp/core/plugin_host.hpp>
#include <srsp/core/scheduler.hpp>
#include <srsp/core/time_service.hpp>
#include <srsp/core_api.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cstdlib>
#include <fstream>
#include <new>

#if defined(_WIN32)
#include <malloc.h>
#endif

struct srsp_context {
  srsp_context_config config{};
  srsp::core::TimeService clock{1'000'000, 0};
  srsp::core::Diagnostics diagnostics;
  srsp::core::Scheduler scheduler{clock, &diagnostics};
  std::vector<std::unique_ptr<srsp::core::PluginHost>> hosts;
  std::map<std::string, std::size_t> plugin_index;
  struct Subscription {
    uint64_t token = 0;
    std::string topic;
    srsp_event_fn callback = nullptr;
    void* user = nullptr;
  };
  std::vector<Subscription> subscriptions;
  uint64_t next_token = 1;
  bool dispatching = false;
};

namespace {

void set_error(srsp_error* err, srsp_status code, const char* message) noexcept {
  if (err == nullptr) {
    return;
  }
  err->struct_size = sizeof(srsp_error);
  err->code = code;
  err->message = message;
  err->detail_json = nullptr;
}

void SRSP_CALL ctx_log(void* user, int32_t level, srsp_str message) {
  auto* ctx = static_cast<srsp_context*>(user);
  if (ctx != nullptr && ctx->config.log != nullptr) {
    ctx->config.log(ctx->config.log_user, level, message);
  }
}

double SRSP_CALL ctx_time(void* user) {
  auto* ctx = static_cast<srsp_context*>(user);
  return ctx != nullptr ? static_cast<double>(ctx->clock.now_ns()) * 1e-9 : 0.0;
}

int64_t SRSP_CALL ctx_time_ns(void* user) {
  auto* ctx = static_cast<srsp_context*>(user);
  return ctx != nullptr ? ctx->clock.now_ns() : 0;
}

srsp_status SRSP_CALL ctx_subscribe(void* user, srsp_str topic, srsp_event_fn callback,
                                    void* callback_user, uint64_t* out_token) {
  auto* ctx = static_cast<srsp_context*>(user);
  if (ctx == nullptr || topic.data == nullptr || topic.size == 0 || callback == nullptr ||
      out_token == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  srsp_context::Subscription entry;
  entry.token = ctx->next_token++;
  entry.topic.assign(topic.data, static_cast<size_t>(topic.size));
  entry.callback = callback;
  entry.user = callback_user;
  ctx->subscriptions.push_back(std::move(entry));
  *out_token = ctx->subscriptions.back().token;
  return SRSP_OK;
}

srsp_status SRSP_CALL ctx_unsubscribe(void* user, uint64_t token) {
  auto* ctx = static_cast<srsp_context*>(user);
  if (ctx == nullptr || token == 0) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  // Idempotent: removing an unknown token is not an error.
  ctx->subscriptions.erase(std::remove_if(ctx->subscriptions.begin(), ctx->subscriptions.end(),
                                          [token](const srsp_context::Subscription& entry) {
                                            return entry.token == token;
                                          }),
                           ctx->subscriptions.end());
  return SRSP_OK;
}
srsp_status SRSP_CALL ctx_alloc(void*, uint64_t size, uint64_t alignment, void** out) {
  if (out == nullptr || size == 0) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (alignment < alignof(void*)) {
    alignment = alignof(void*);
  }
#if defined(_WIN32)
  *out = _aligned_malloc(static_cast<size_t>(size), static_cast<size_t>(alignment));
#else
  if (posix_memalign(out, static_cast<size_t>(alignment), static_cast<size_t>(size)) != 0) {
    *out = nullptr;
  }
#endif
  return *out != nullptr ? SRSP_OK : SRSP_E_OUT_OF_MEMORY;
}

namespace {

/// Returns 1 when the lock pins id at version, 0 when it does not pin id, and
/// -1 when id is pinned at another version.
int lock_pin_state(const std::string& lock_path, const std::string& id,
                   const std::string& version) {
  std::ifstream input(lock_path, std::ios::binary);
  if (!input) {
    return 0;
  }
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::size_t at = line.find('@');
    if (at == std::string::npos || line.substr(0, at) != id) {
      continue;
    }
    const std::size_t hash = line.find('#', at);
    const std::string locked =
        line.substr(at + 1, hash == std::string::npos ? std::string::npos : hash - at - 1);
    return locked == version ? 1 : -1;
  }
  return 0;
}

}  // namespace
void SRSP_CALL ctx_free(void*, void* ptr) {
#if defined(_WIN32)
  _aligned_free(ptr);
#else
  std::free(ptr);
#endif
}

srsp_status SRSP_CALL ctx_publish(void* user, srsp_str topic, srsp_bytes payload,
                                  uint64_t schema_hash) {
  auto* ctx = static_cast<srsp_context*>(user);
  if (ctx == nullptr || topic.data == nullptr || topic.size == 0) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (ctx->dispatching) {
    // A callback that publishes again would recurse without bound.
    return SRSP_E_INVALID_STATE;
  }
  const std::string name(topic.data, static_cast<size_t>(topic.size));
  std::vector<srsp_context::Subscription> snapshot;
  for (const auto& entry : ctx->subscriptions) {
    if (entry.topic == name) {
      snapshot.push_back(entry);
    }
  }
  ctx->dispatching = true;
  for (const auto& entry : snapshot) {
    entry.callback(entry.user, topic, payload, schema_hash);
  }
  ctx->dispatching = false;
  return SRSP_OK;
}

srsp_status SRSP_CALL ctx_shm_map(void*, srsp_str, uint64_t, int32_t, void**) {
  return SRSP_E_UNSUPPORTED;
}

void SRSP_CALL ctx_shm_unmap(void*, void*, uint64_t) {}

srsp_host_v1 make_services(void* user) {
  srsp_host_v1 services{};
  services.struct_size = sizeof(srsp_host_v1);
  // Every callback reaches the owning context through this pointer; a
  // null value silently disables publish and log.
  services.user = user;
  services.log = ctx_log;
  services.time_tai = ctx_time;
  services.time_tai_ns = ctx_time_ns;
  services.alloc = ctx_alloc;
  services.free = ctx_free;
  services.publish = ctx_publish;
  services.shm_map = ctx_shm_map;
  services.shm_unmap = ctx_shm_unmap;
  services.subscribe = ctx_subscribe;
  services.unsubscribe = ctx_unsubscribe;
  return services;
}

}  // namespace

extern "C" {

SRSP_CORE_API uint32_t SRSP_CALL srsp_core_api_version(void) {
  return (SRSP_CORE_API_MAJOR << 16) | SRSP_CORE_API_MINOR;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_context_create(const srsp_context_config* config,
                                                        srsp_context** out, srsp_error* err) {
  if (out == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "out context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  *out = nullptr;

  auto* ctx = new (std::nothrow) srsp_context();
  if (ctx == nullptr) {
    set_error(err, SRSP_E_OUT_OF_MEMORY, "context allocation failed");
    return SRSP_E_OUT_OF_MEMORY;
  }
  ctx->config.struct_size = sizeof(srsp_context_config);
  ctx->config.log = nullptr;
  ctx->config.log_user = nullptr;
  ctx->config.data_dir = srsp_str{};
  ctx->config.flags = 0;
  ctx->config.integrator = 0;  // rk4
  ctx->config.solver = 0;      // composite
  ctx->config.renderer = 0;    // auto

  if (config != nullptr) {
    const std::size_t copy = config->struct_size < sizeof(srsp_context_config)
                                 ? config->struct_size
                                 : sizeof(srsp_context_config);
    std::memcpy(&ctx->config, config, copy);
    ctx->config.struct_size = sizeof(srsp_context_config);

    // Appended fields are only present when the caller passed a newer struct.
    const std::size_t base = offsetof(srsp_context_config, integrator);
    if (config->struct_size >= base + sizeof(uint32_t)) {
      if (ctx->config.integrator > 1u) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "integrator must be 0 or 1");
        delete ctx;
        return SRSP_E_INVALID_ARGUMENT;
      }
    }
    if (config->struct_size >= base + 2 * sizeof(uint32_t)) {
      if (ctx->config.solver > 1u) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "solver must be 0 or 1");
        delete ctx;
        return SRSP_E_INVALID_ARGUMENT;
      }
      if (ctx->config.solver == 1u) {
        set_error(err, SRSP_E_UNSUPPORTED, "articulated solver is reserved");
        delete ctx;
        return SRSP_E_UNSUPPORTED;
      }
    }
    if (config->struct_size >= base + 3 * sizeof(uint32_t)) {
      if (ctx->config.renderer > 3u) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "renderer must be 0..3");
        delete ctx;
        return SRSP_E_INVALID_ARGUMENT;
      }
    }
  }
  *out = ctx;
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_context_get_config(const srsp_context* ctx,
                                                            srsp_context_config* out,
                                                            srsp_error* err) {
  if (ctx == nullptr || out == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context or out is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  *out = ctx->config;
  return SRSP_OK;
}

SRSP_CORE_API void SRSP_CALL srsp_context_destroy(srsp_context* ctx) {
  delete ctx;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_load_project(srsp_context* ctx, srsp_str path,
                                                      srsp_error* err) {
  (void)ctx;
  (void)path;
  set_error(err, SRSP_E_UNSUPPORTED, "project loading lands in M1");
  return SRSP_E_UNSUPPORTED;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_unload_project(srsp_context* ctx, srsp_error* err) {
  (void)ctx;
  set_error(err, SRSP_E_UNSUPPORTED, "project loading lands in M1");
  return SRSP_E_UNSUPPORTED;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_load_plugin(srsp_context* ctx, srsp_str library_path,
                                                     srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  auto host = std::make_unique<srsp::core::PluginHost>(make_services(ctx));
  srsp_status status = host->load(
      std::string_view(library_path.data != nullptr ? library_path.data : "", library_path.size),
      err);
  if (status != SRSP_OK) {
    return status;
  }
  const std::string id = host->plugin_id();
  if (!id.empty() && ctx->plugin_index.find(id) != ctx->plugin_index.end()) {
    host->unload();
    static thread_local std::string message;
    message = "plugin \x27" + id + "\x27 is already loaded";
    set_error(err, SRSP_E_INVALID_STATE, message.c_str());
    return SRSP_E_INVALID_STATE;
  }
  status = host->init(srsp_str{}, err);
  if (status != SRSP_OK) {
    host->unload();
    return status;
  }
  ctx->plugin_index[id] = ctx->hosts.size();
  ctx->hosts.push_back(std::move(host));
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_load_plugin_pinned(srsp_context* ctx,
                                                            srsp_str library_path,
                                                            srsp_str lock_path, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  auto host = std::make_unique<srsp::core::PluginHost>(make_services(ctx));
  srsp_status status = host->load(
      std::string_view(library_path.data != nullptr ? library_path.data : "", library_path.size),
      err);
  if (status != SRSP_OK) {
    return status;
  }
  const std::string id = host->plugin_id();
  const srsp_plugin_v1* plugin = host->plugin();
  const std::string version =
      plugin != nullptr && plugin->version != nullptr ? plugin->version : "";
  const std::string lock(lock_path.data != nullptr ? lock_path.data : "", lock_path.size);
  const int pin = lock_pin_state(lock, id, version);
  if (pin != 1) {
    host->unload();
    if (pin < 0) {
      set_error(err, SRSP_E_VERSION_MISMATCH, "plugin version does not match the lock");
      return SRSP_E_VERSION_MISMATCH;
    }
    set_error(err, SRSP_E_NOT_FOUND, "plugin is not pinned by the lock");
    return SRSP_E_NOT_FOUND;
  }
  status = host->init(srsp_str{}, err);
  if (status != SRSP_OK) {
    host->unload();
    return status;
  }
  ctx->plugin_index[id] = ctx->hosts.size();
  ctx->hosts.push_back(std::move(host));
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_unload_plugin(srsp_context* ctx, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (ctx->hosts.empty()) {
    set_error(err, SRSP_E_NOT_READY, "no plugin is loaded");
    return SRSP_E_NOT_READY;
  }
  for (auto& host : ctx->hosts) {
    host->unload();
  }
  ctx->hosts.clear();
  ctx->plugin_index.clear();
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_start(srsp_context* ctx, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  ctx->clock.resume();
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_pause(srsp_context* ctx, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  ctx->clock.pause();
  return SRSP_OK;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_step(srsp_context* ctx, uint64_t steps, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (ctx->hosts.empty()) {
    set_error(err, SRSP_E_NOT_READY, "no plugin is loaded");
    return SRSP_E_NOT_READY;
  }
  const uint64_t executed = ctx->scheduler.run(steps, nullptr);
  if (executed != steps) {
    set_error(err, SRSP_E_NOT_READY, "clock is paused");
    return SRSP_E_NOT_READY;
  }
  return SRSP_OK;
}

SRSP_CORE_API int64_t SRSP_CALL srsp_time_tai_ns(const srsp_context* ctx) {
  return ctx != nullptr ? ctx->clock.now_ns() : 0;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_get_snapshot(srsp_context* ctx, srsp_buffer* out,
                                                      srsp_error* err) {
  (void)ctx;
  (void)out;
  set_error(err, SRSP_E_UNSUPPORTED, "Arrow snapshots are serialized in M1 (core_api 0.2)");
  return SRSP_E_UNSUPPORTED;
}

SRSP_CORE_API void SRSP_CALL srsp_buffer_release(srsp_context* ctx, srsp_buffer* buffer) {
  if (ctx == nullptr || buffer == nullptr) {
    return;
  }
  ctx_free(nullptr, buffer->data);
  buffer->data = nullptr;
  buffer->size = 0;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_subscribe(srsp_context* ctx, srsp_str topic,
                                                   srsp_event_fn callback, void* user,
                                                   srsp_subscription* out, srsp_error* err) {
  if (ctx == nullptr || out == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context or out is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  const srsp_status status = ctx_subscribe(ctx, topic, callback, user, out);
  if (status != SRSP_OK) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "invalid topic or callback");
  }
  return status;
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_unsubscribe(srsp_context* ctx, srsp_subscription id,
                                                     srsp_error* err) {
  (void)err;
  return ctx_unsubscribe(ctx, id);
}

SRSP_CORE_API srsp_status SRSP_CALL srsp_plugin_identity(srsp_context* ctx, srsp_buffer* out,
                                                         srsp_error* err) {
  if (ctx == nullptr || out == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context or out is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  out->data = nullptr;
  out->size = 0;
  if (ctx->hosts.empty()) {
    set_error(err, SRSP_E_INVALID_STATE, "no plugin is loaded");
    return SRSP_E_INVALID_STATE;
  }
  const srsp_plugin_v1* plugin = ctx->hosts.front()->plugin();
  const std::string id = ctx->hosts.front()->plugin_id();
  const std::string version =
      plugin != nullptr && plugin->version != nullptr ? plugin->version : "";
  const std::string identity =
      id + "|" + version + "|" + std::to_string(static_cast<unsigned>(SRSP_ABI_MAJOR));

  void* memory = nullptr;
  const srsp_status status = ctx_alloc(nullptr, identity.size(), alignof(std::uint8_t), &memory);
  if (status != SRSP_OK || memory == nullptr) {
    set_error(err, status == SRSP_OK ? SRSP_E_OUT_OF_MEMORY : status, "identity allocation failed");
    return status == SRSP_OK ? SRSP_E_OUT_OF_MEMORY : status;
  }
  std::memcpy(memory, identity.data(), identity.size());
  out->data = static_cast<std::uint8_t*>(memory);
  out->size = identity.size();
  return SRSP_OK;
}
SRSP_CORE_API srsp_status SRSP_CALL srsp_plugin_call(srsp_context* ctx, srsp_str plugin_id,
                                                     srsp_str method, srsp_bytes request,
                                                     srsp_buffer* response, srsp_error* err) {
  if (ctx == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "context is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (ctx->hosts.empty()) {
    set_error(err, SRSP_E_NOT_READY, "no plugin is loaded");
    return SRSP_E_NOT_READY;
  }
  std::size_t index = 0;
  if (plugin_id.data != nullptr && plugin_id.size > 0) {
    const std::string id(plugin_id.data, static_cast<std::size_t>(plugin_id.size));
    const auto it = ctx->plugin_index.find(id);
    if (it == ctx->plugin_index.end()) {
      set_error(err, SRSP_E_NOT_FOUND, "plugin is not loaded");
      return SRSP_E_NOT_FOUND;
    }
    index = it->second;
  }
  return ctx->hosts[index]->call(method, request, response, err);
}

}  // extern "C"
