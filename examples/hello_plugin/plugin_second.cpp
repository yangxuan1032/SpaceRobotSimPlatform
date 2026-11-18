// Minimal second plugin used by the multi-plugin loading test (W6.7).
#include <srsp/plugin_api.h>

#include <cstdint>
#include <cstring>
#include <string>

#include <cstddef>

namespace {

void set_error(srsp_error* err, srsp_status code, const char* message) {
  if (err == nullptr) {
    return;
  }
  err->code = code;
  err->message = message;
  err->detail_json = nullptr;
}

srsp_status reply(const srsp_host_v1* host, const char* text, srsp_buffer* out) {
  if (out == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  out->data = nullptr;
  out->size = 0;
  void* memory = nullptr;
  const std::size_t size = std::strlen(text);
  if (host == nullptr || host->alloc == nullptr) {
    return SRSP_E_NOT_READY;
  }
  if (host->alloc(host->user, size, 8, &memory) != SRSP_OK || memory == nullptr) {
    return SRSP_E_OUT_OF_MEMORY;
  }
  std::memcpy(memory, text, size);
  out->data = static_cast<std::uint8_t*>(memory);
  out->size = size;
  return SRSP_OK;
}

struct SecondPlugin {
  const srsp_host_v1* host = nullptr;
};

srsp_status SRSP_CALL init(void* self_ptr, const srsp_host_v1* host, srsp_str, srsp_error* err) {
  auto* self = static_cast<SecondPlugin*>(self_ptr);
  if (self == nullptr || host == nullptr || host->alloc == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "host services are incomplete");
    return SRSP_E_INVALID_ARGUMENT;
  }
  self->host = host;
  return SRSP_OK;
}

srsp_status SRSP_CALL call(void* self_ptr, srsp_str method, srsp_bytes, srsp_buffer* response,
                           srsp_error* err) {
  auto* self = static_cast<SecondPlugin*>(self_ptr);
  if (self == nullptr) {
    set_error(err, SRSP_E_INVALID_STATE, "plugin instance is null");
    return SRSP_E_INVALID_STATE;
  }
  const std::string name(method.data, static_cast<std::size_t>(method.size));
  if (name == "core.describe") {
    return reply(self->host,
                 R"({"id":"org.srsp.examples.second","methods":["core.describe","core.ping"]})",
                 response);
  }
  if (name == "core.ping") {
    return reply(self->host, R"({"ok":true,"second":true})", response);
  }
  set_error(err, SRSP_E_UNSUPPORTED, "unknown method");
  return SRSP_E_UNSUPPORTED;
}

srsp_status SRSP_CALL checkpoint(void*, srsp_buffer* out, srsp_error* err) {
  if (out == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "out is null");
    return SRSP_E_INVALID_ARGUMENT;
  }
  out->data = nullptr;
  out->size = 0;
  return SRSP_OK;
}

srsp_status SRSP_CALL restore(void*, srsp_bytes, srsp_error*) {
  return SRSP_OK;
}
void SRSP_CALL shutdown(void*) {}

SecondPlugin& instance() {
  static SecondPlugin plugin;
  return plugin;
}

}  // namespace

extern "C" SRSP_EXPORT const srsp_plugin_v1* SRSP_CALL srsp_plugin_query(uint32_t host_abi_major,
                                                                         const srsp_host_v1*) {
  if (host_abi_major != SRSP_ABI_MAJOR) {
    return nullptr;
  }
  static const srsp_plugin_v1 api = {sizeof(srsp_plugin_v1),
                                     "org.srsp.examples.second",
                                     "0.1.0",
                                     &instance(),
                                     init,
                                     call,
                                     checkpoint,
                                     restore,
                                     shutdown};
  return &api;
}