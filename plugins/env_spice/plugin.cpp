// SRSP environment plugin: NAIF CSPICE ephemeris (B-1 minimal slice).
//
// Capability: srsp.env/ephemeris@1 (alias ephemeris).
// Methods: core.describe, core.ping, ephemeris.bodies, ephemeris.state.
// eclipse is intentionally rejected until the B-2 slice.
//
// Build with -DSRSP_ENABLE_SPICE_PLUGIN=ON and SRSP_CSPICE_SOURCE_DIR pointing
// at an extracted official NAIF N0067 source tree. The CSPICE static library
// is built inside the build tree; no CSPICE binary is stored in this repository.

#include <srsp/plugin_api.h>

#include <cmath>
#include <cstring>
#include <string>

#include <SpiceUsr.h>
#include <cstdio>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;

struct SpicePluginState {
  const srsp_host_v1* host = nullptr;
  bool kernels_loaded = false;
};

SpicePluginState& instance() {
  static SpicePluginState plugin;
  return plugin;
}

// Error messages must stay valid until the host consumes them. Calls are on
// the simulation thread per the ABI contract, so a single static buffer is
// sufficient (same approach as the hello fixture).
char g_error_message[1024] = {0};

void set_error(srsp_error* err, srsp_status code, const char* message) {
  std::snprintf(g_error_message, sizeof(g_error_message), "%s", message);
  if (err != nullptr) {
    err->code = code;
    err->message = g_error_message;
    err->detail_json = nullptr;
  }
}

void clear_cspice_error() noexcept {
  reset_c();
}

bool cspice_error_message(std::string* out) {
  if (!failed_c()) {
    return false;
  }
  SpiceChar message[1841] = {0};
  getmsg_c("LONG", 1841, message);
  if (out != nullptr) {
    *out = message;
  }
  reset_c();
  return true;
}

std::string json_for_request(srsp_bytes request) {
  if (request.data == nullptr || request.size == 0) {
    return "{}";
  }
  return std::string(reinterpret_cast<const char*>(request.data),
                     static_cast<size_t>(request.size));
}

srsp_status reply_json(SpicePluginState* self, const json& value, srsp_buffer* out) {
  if (out == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  out->data = nullptr;
  out->size = 0;
  if (self == nullptr || self->host == nullptr || self->host->alloc == nullptr) {
    return SRSP_E_NOT_READY;
  }
  const std::string text = value.dump();
  void* memory = nullptr;
  const srsp_status status =
      self->host->alloc(self->host->user, static_cast<uint64_t>(text.size()), 8, &memory);
  if (status != SRSP_OK || memory == nullptr) {
    return SRSP_E_OUT_OF_MEMORY;
  }
  std::memcpy(memory, text.data(), text.size());
  out->data = static_cast<uint8_t*>(memory);
  out->size = static_cast<uint64_t>(text.size());
  return SRSP_OK;
}

bool required_string(const json& request, const char* key, std::string* out) {
  const auto found = request.find(key);
  if (found == request.end() || !found->is_string()) {
    return false;
  }
  const std::string value = found->get<std::string>();
  if (value.empty()) {
    return false;
  }
  *out = value;
  return true;
}

srsp_status SRSP_CALL plugin_init(void* self_ptr, const srsp_host_v1* host, srsp_str config_json,
                                  srsp_error* err) {
  auto* self = static_cast<SpicePluginState*>(self_ptr);
  if (self == nullptr || host == nullptr || host->alloc == nullptr || host->free == nullptr) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "host services are incomplete");
    return SRSP_E_INVALID_ARGUMENT;
  }
  self->host = host;
  self->kernels_loaded = false;

  json config;
  try {
    const std::string text(config_json.data, static_cast<size_t>(config_json.size));
    config = json::parse(text);
  } catch (const std::exception& exception) {
    set_error(err, SRSP_E_INVALID_ARGUMENT,
              (std::string("invalid config JSON: ") + exception.what()).c_str());
    return SRSP_E_INVALID_ARGUMENT;
  }
  if (!config.is_object() || !config.contains("kernels") || !config["kernels"].is_array() ||
      config["kernels"].empty()) {
    set_error(err, SRSP_E_INVALID_ARGUMENT, "config requires a non-empty kernels array");
    return SRSP_E_INVALID_ARGUMENT;
  }

  clear_cspice_error();
  kclear_c();
  erract_c("SET", 0, "RETURN");
  errprt_c("SET", 0, "NONE");
  for (const auto& entry : config["kernels"]) {
    if (!entry.is_string() || entry.get<std::string>().empty()) {
      set_error(err, SRSP_E_INVALID_ARGUMENT, "kernels entries must be non-empty strings");
      return SRSP_E_INVALID_ARGUMENT;
    }
    const std::string path = entry.get<std::string>();
    furnsh_c(path.c_str());
    std::string spice_message;
    if (cspice_error_message(&spice_message)) {
      kclear_c();
      set_error(err, SRSP_E_INVALID_ARGUMENT, ("could not load kernel: " + spice_message).c_str());
      return SRSP_E_INVALID_ARGUMENT;
    }
  }
  reset_c();
  self->kernels_loaded = true;
  if (host->log != nullptr) {
    host->log(host->user, SRSP_LOG_INFO,
              SRSP_STR_LITERAL("org.srsp.env.spice initialised with kernels"));
  }
  return SRSP_OK;
}

srsp_status SRSP_CALL plugin_call(void* self_ptr, srsp_str method, srsp_bytes request,
                                  srsp_buffer* response, srsp_error* err) {
  auto* self = static_cast<SpicePluginState*>(self_ptr);
  if (self == nullptr) {
    set_error(err, SRSP_E_INVALID_STATE, "plugin instance is null");
    return SRSP_E_INVALID_STATE;
  }
  try {
    const std::string name(method.data, static_cast<size_t>(method.size));
    const json request_json = json::parse(json_for_request(request));

    if (name == "core.describe") {
      return reply_json(
          self,
          json{{"id", "org.srsp.env.spice"},
               {"version", "0.1.0"},
               {"capabilities", json::array({{{"name", "srsp.env/ephemeris"},
                                              {"version", "1.0"},
                                              {"alias", "ephemeris"}}})},
               {"methods", json::array({"core.describe", "core.ping", "ephemeris.bodies",
                                        "ephemeris.state", "ephemeris.eclipse"})}},
          response);
    }
    if (name == "core.ping") {
      return reply_json(self, json{{"ok", true}}, response);
    }
    if (name == "ephemeris.bodies") {
      return reply_json(
          self,
          json{{"bodies", json::array({{{"id", "SUN"}}, {{"id", "EARTH"}}, {{"id", "MOON"}}})},
               {"frame", "J2000"}},
          response);
    }
    if (name == "ephemeris.eclipse") {
      set_error(err, SRSP_E_UNSUPPORTED, "eclipse is not implemented in the B-1 slice");
      return SRSP_E_UNSUPPORTED;
    }
    if (name == "ephemeris.state") {
      if (!self->kernels_loaded) {
        set_error(err, SRSP_E_NOT_READY, "SPICE kernels are not loaded");
        return SRSP_E_NOT_READY;
      }
      if (!request_json.is_object()) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "state request must be a JSON object");
        return SRSP_E_INVALID_ARGUMENT;
      }
      std::string target;
      std::string observer;
      if (!required_string(request_json, "target", &target) ||
          !required_string(request_json, "observer", &observer)) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "state requires target and observer strings");
        return SRSP_E_INVALID_ARGUMENT;
      }
      std::string frame = "J2000";
      std::string abcorr = "NONE";
      if (request_json.contains("frame")) {
        if (!request_json["frame"].is_string() ||
            request_json["frame"].get<std::string>().empty()) {
          set_error(err, SRSP_E_INVALID_ARGUMENT, "frame must be a non-empty string");
          return SRSP_E_INVALID_ARGUMENT;
        }
        frame = request_json["frame"].get<std::string>();
      }
      if (request_json.contains("abcorr")) {
        if (!request_json["abcorr"].is_string() ||
            request_json["abcorr"].get<std::string>().empty()) {
          set_error(err, SRSP_E_INVALID_ARGUMENT, "abcorr must be a non-empty string");
          return SRSP_E_INVALID_ARGUMENT;
        }
        abcorr = request_json["abcorr"].get<std::string>();
      }
      if (!request_json.contains("et") || !request_json["et"].is_number()) {
        set_error(err, SRSP_E_INVALID_ARGUMENT,
                  "state requires a numeric et (TDB seconds past J2000)");
        return SRSP_E_INVALID_ARGUMENT;
      }
      const double et = request_json["et"].get<double>();
      if (!std::isfinite(et)) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, "et must be finite");
        return SRSP_E_INVALID_ARGUMENT;
      }

      clear_cspice_error();
      SpiceDouble state[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
      SpiceDouble light_time = 0.0;
      spkezr_c(target.c_str(), et, frame.c_str(), abcorr.c_str(), observer.c_str(), state,
               &light_time);
      std::string spice_message;
      if (cspice_error_message(&spice_message)) {
        set_error(err, SRSP_E_INVALID_ARGUMENT, ("SPICE state failed: " + spice_message).c_str());
        return SRSP_E_INVALID_ARGUMENT;
      }
      // CSPICE spkezr returns position in km and velocity in km/s; the SRSP
      // contract uses SI metres and metres/second.
      for (double& value : state) {
        value *= 1000.0;
      }
      for (double value : state) {
        if (!std::isfinite(value)) {
          set_error(err, SRSP_E_INTERNAL, "SPICE returned a non-finite state");
          return SRSP_E_INTERNAL;
        }
      }
      return reply_json(self,
                        json{{"target", target},
                             {"observer", observer},
                             {"frame", frame},
                             {"abcorr", abcorr},
                             {"et", et},
                             {"position_m", json::array({state[0], state[1], state[2]})},
                             {"velocity_m_s", json::array({state[3], state[4], state[5]})},
                             {"light_time_s", light_time}},
                        response);
    }

    set_error(err, SRSP_E_UNSUPPORTED, "unknown method");
    return SRSP_E_UNSUPPORTED;
  } catch (const std::exception& exception) {
    set_error(err, SRSP_E_INVALID_ARGUMENT,
              (std::string("invalid request: ") + exception.what()).c_str());
    return SRSP_E_INVALID_ARGUMENT;
  } catch (...) {
    set_error(err, SRSP_E_INTERNAL, "unknown plugin failure");
    return SRSP_E_INTERNAL;
  }
}

void SRSP_CALL plugin_shutdown(void* self_ptr) {
  auto* self = static_cast<SpicePluginState*>(self_ptr);
  if (self != nullptr) {
    kclear_c();
    self->kernels_loaded = false;
    if (self->host != nullptr && self->host->log != nullptr) {
      self->host->log(self->host->user, SRSP_LOG_INFO,
                      SRSP_STR_LITERAL("org.srsp.env.spice shut down"));
    }
  }
}

}  // namespace

extern "C" SRSP_EXPORT const srsp_plugin_v1* SRSP_CALL
srsp_plugin_query(uint32_t host_abi_major, const srsp_host_v1* /*host*/) {
  if (host_abi_major != SRSP_ABI_MAJOR) {
    return nullptr;
  }
  static const srsp_plugin_v1 api = {sizeof(srsp_plugin_v1),
                                     "org.srsp.env.spice",
                                     "0.1.0",
                                     &instance(),
                                     plugin_init,
                                     plugin_call,
                                     nullptr,
                                     nullptr,
                                     plugin_shutdown};
  return &api;
}
