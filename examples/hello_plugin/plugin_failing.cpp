// Plugin whose init fails, used by the fault-isolation test (W6.7).
#include <srsp/plugin_api.h>

namespace {

void set_error(srsp_error* err, srsp_status code, const char* message) {
  if (err == nullptr) {
    return;
  }
  err->code = code;
  err->message = message;
  err->detail_json = nullptr;
}

srsp_status SRSP_CALL fail_init(void*, const srsp_host_v1*, srsp_str, srsp_error* err) {
  set_error(err, SRSP_E_INVALID_STATE, "this plugin refuses to initialise");
  return SRSP_E_INVALID_STATE;
}

srsp_status SRSP_CALL call(void*, srsp_str, srsp_bytes, srsp_buffer*, srsp_error* err) {
  set_error(err, SRSP_E_NOT_READY, "plugin never initialised");
  return SRSP_E_NOT_READY;
}

srsp_status SRSP_CALL checkpoint(void*, srsp_buffer*, srsp_error*) {
  return SRSP_OK;
}
srsp_status SRSP_CALL restore(void*, srsp_bytes, srsp_error*) {
  return SRSP_OK;
}
void SRSP_CALL shutdown(void*) {}

}  // namespace

extern "C" SRSP_EXPORT const srsp_plugin_v1* SRSP_CALL srsp_plugin_query(uint32_t host_abi_major,
                                                                         const srsp_host_v1*) {
  if (host_abi_major != SRSP_ABI_MAJOR) {
    return nullptr;
  }
  static const srsp_plugin_v1 api = {sizeof(srsp_plugin_v1),
                                     "org.srsp.examples.failing",
                                     "0.1.0",
                                     nullptr,
                                     &fail_init,
                                     &call,
                                     &checkpoint,
                                     &restore,
                                     &shutdown};
  return &api;
}
