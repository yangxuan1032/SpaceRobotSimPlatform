// Manual host self-test for the optional org.srsp.env.spice plugin (B-1).
//
// Usage: srsp_env_spice_host <plugin.json> <lsk> <spk>
// Not registered with ctest: default builds without CSPICE keep the 110-test
// count. The host_test uses the real PluginHost manifest loader/init/call path.

#include <srsp/core/plugin_host.hpp>
#include <srsp/core/world.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <cstdio>
#include <cstdlib>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;

struct HostState {
  int log_count = 0;
};

void SRSP_CALL host_log(void* user, int32_t level, srsp_str message) {
  auto* state = static_cast<HostState*>(user);
  if (state != nullptr) {
    ++state->log_count;
  }
  (void)level;
  if (message.data != nullptr) {
    std::printf("[plugin:%d] %.*s\n", level == 0 ? 0 : level, static_cast<int>(message.size),
                message.data);
  }
}

srsp_status SRSP_CALL host_alloc(void* /*user*/, uint64_t size, uint64_t /*alignment*/,
                                 void** out) {
  if (out == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  *out = std::malloc(static_cast<size_t>(size == 0 ? 1 : size));
  return *out != nullptr ? SRSP_OK : SRSP_E_OUT_OF_MEMORY;
}

void SRSP_CALL host_free(void* /*user*/, void* pointer) {
  std::free(pointer);
}

srsp_host_v1 make_services(HostState* state) {
  srsp_host_v1 services{};
  services.struct_size = sizeof(srsp_host_v1);
  services.user = state;
  services.log = host_log;
  services.alloc = host_alloc;
  services.free = host_free;
  return services;
}

srsp_str string_view(const std::string& text) {
  return srsp_str{text.data(), static_cast<uint64_t>(text.size())};
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) {
    std::fprintf(stderr,
                 "usage: %s <plugin.json> <lsk> <spk> <state|bad-kernel|all>\n"
                 "  all: run load + state + error-path checks (needs lsk and spk)\n",
                 argv[0]);
    return 2;
  }
  const std::string manifest = argv[1];
  const std::string lsk = argv[2];
  const std::string spk = argv[3];
  const std::string mode = argv[4];
  HostState state;
  srsp_host_v1 services = make_services(&state);
  int failures = 0;

  auto expect = [&failures](bool condition, const char* what) {
    if (!condition) {
      std::fprintf(stderr, "FAIL: %s\n", what);
      ++failures;
    } else {
      std::printf("PASS: %s\n", what);
    }
  };

  auto init_config = [&lsk, &spk](const std::vector<std::string>& kernels) {
    return json{{"kernels", kernels}}.dump();
  };

  srsp::core::PluginHost host(services);
  srsp_error err{};
  const srsp_status load_status = host.load_with_manifest(manifest, &err);
  expect(load_status == SRSP_OK, "load_with_manifest succeeds");
  if (load_status != SRSP_OK) {
    std::fprintf(stderr, "  load error: %s\n", err.message != nullptr ? err.message : "unknown");
    return 1;
  }
  expect(host.plugin_id() == "org.srsp.env.spice", "manifest id is org.srsp.env.spice");

  auto call = [&host, &err, &failures](const std::string& method, const json& request,
                                       srsp_status* status) {
    std::string request_text = request.dump();
    srsp_buffer out{};
    err = srsp_error{};
    const srsp_status result = host.call(
        string_view(method),
        srsp_bytes{reinterpret_cast<const uint8_t*>(request_text.data()), request_text.size()},
        &out, &err);
    if (status != nullptr) {
      *status = result;
    }
    std::string text;
    if (out.data != nullptr) {
      text.assign(reinterpret_cast<const char*>(out.data), static_cast<size_t>(out.size));
      host_free(nullptr, out.data);
    }
    if (result != SRSP_OK) {
      return json::object();
    }
    try {
      return json::parse(text);
    } catch (const std::exception& exception) {
      std::fprintf(stderr, "  invalid response JSON: %s\n", exception.what());
      ++failures;
      return json::object();
    }
  };

  if (mode == "bad-kernel") {
    const std::string config = init_config({lsk, "C:/definitely/not/a/kernel.bsp"});
    const srsp_status init_status = host.init(string_view(config), &err);
    expect(init_status != SRSP_OK, "init with a missing kernel fails");
    std::printf("init error: %s\n", err.message != nullptr ? err.message : "unknown");
    return failures == 0 ? 0 : 1;
  }

  if (mode == "init-failure") {
    const std::string config = init_config({});
    const srsp_status init_status = host.init(string_view(config), &err);
    expect(init_status != SRSP_OK, "init with empty kernels fails");
    const std::string invalid_json = "{not json";
    const srsp_status json_status = host.init(string_view(invalid_json), &err);
    expect(json_status != SRSP_OK, "init with invalid config JSON fails");
    return failures == 0 ? 0 : 1;
  }

  const std::string config = init_config({lsk, spk});
  const srsp_status init_status = host.init(string_view(config), &err);
  expect(init_status == SRSP_OK, "init with official LSK + de440s succeeds");
  if (init_status != SRSP_OK) {
    std::fprintf(stderr, "  init error: %s\n", err.message != nullptr ? err.message : "unknown");
    return 1;
  }

  srsp_status status = SRSP_OK;
  const json describe = call("core.describe", json::object(), &status);
  expect(status == SRSP_OK && describe.value("id", "") == "org.srsp.env.spice",
         "core.describe reports plugin id");
  const json ping = call("core.ping", json::object(), &status);
  expect(status == SRSP_OK && ping.value("ok", false), "core.ping succeeds");

  const json bodies = call("ephemeris.bodies", json::object(), &status);
  bool has_sun = false;
  bool has_earth = false;
  bool has_moon = false;
  if (bodies.contains("bodies") && bodies["bodies"].is_array()) {
    for (const auto& body : bodies["bodies"]) {
      const std::string id = body.value("id", "");
      has_sun = has_sun || id == "SUN";
      has_earth = has_earth || id == "EARTH";
      has_moon = has_moon || id == "MOON";
    }
  }
  expect(status == SRSP_OK && has_sun && has_earth && has_moon,
         "ephemeris.bodies lists SUN, EARTH, MOON");

  const json request{{"target", "EARTH"},
                     {"observer", "SUN"},
                     {"frame", "J2000"},
                     {"abcorr", "NONE"},
                     {"et", 788961600.0}};
  const json state_reply = call("ephemeris.state", request, &status);
  expect(status == SRSP_OK && state_reply.contains("position_m") &&
             state_reply.contains("velocity_m_s"),
         "ephemeris.state returns position/velocity");
  if (status == SRSP_OK && state_reply.contains("position_m") &&
      state_reply.contains("velocity_m_s")) {
    const auto& position = state_reply["position_m"];
    const auto& velocity = state_reply["velocity_m_s"];
    const double distance = std::sqrt(position[0].get<double>() * position[0].get<double>() +
                                      position[1].get<double>() * position[1].get<double>() +
                                      position[2].get<double>() * position[2].get<double>());
    const double speed = std::sqrt(velocity[0].get<double>() * velocity[0].get<double>() +
                                   velocity[1].get<double>() * velocity[1].get<double>() +
                                   velocity[2].get<double>() * velocity[2].get<double>());
    const double light_time = state_reply.value("light_time_s", 0.0);
    std::printf("  Earth-Sun: distance_m=%.17g speed_m_s=%.17g light_time_s=%.17g\n", distance,
                speed, light_time);
    expect(distance > 1.4e11 && distance < 1.55e11, "Earth-Sun distance ~0.983 AU");
    expect(speed > 2.8e4 && speed < 3.2e4, "Earth-Sun speed ~30 km/s");
    expect(light_time > 450.0 && light_time < 550.0, "light time ~490 s");
  }

  const json bad_target{{"target", "NOT_A_BODY"}, {"observer", "SUN"}, {"et", 788961600.0}};
  call("ephemeris.state", bad_target, &status);
  expect(status != SRSP_OK, "unknown target returns an error");
  const json missing_et{{"target", "EARTH"}, {"observer", "SUN"}};
  call("ephemeris.state", missing_et, &status);
  expect(status != SRSP_OK, "missing et returns an error");
  const json eclipse = call("ephemeris.eclipse", request, &status);
  expect(status == SRSP_E_UNSUPPORTED && eclipse.is_object(),
         "ephemeris.eclipse is explicit unsupported");
  const json recovered = call("core.ping", json::object(), &status);
  expect(status == SRSP_OK && recovered.value("ok", false), "plugin recovers after a failed call");

  // B-2 provider hook: World consumes the plugin through set_ephemeris_provider.
  {
    using srsp::core::World;
    World world;
    std::string world_error;
    srsp::core::EnvironmentSpec spec;
    spec.earth.mu = 3.986004418e14;
    spec.earth.radius_m = 6.371e6;
    spec.sun.mu = 1.32712440018e20;
    spec.sun.radius_m = 6.96e8;
    spec.moon.mu = 4.9028e12;
    spec.use_third_body = true;
    world.set_environment(spec);

    int provider_calls = 0;
    const double epoch_et = 788961600.0;
    world.set_ephemeris_provider([&](const std::string& body, double time_s,
                                     World::EphemerisBodyState* out, std::string* provider_error) {
      ++provider_calls;
      if (body == "EARTH") {
        out->position_m = {0.0, 0.0, 0.0};
        out->velocity_m_s = {0.0, 0.0, 0.0};
        return true;
      }
      const json request_ephemeris{{"target", body},
                                   {"observer", "EARTH"},
                                   {"frame", "J2000"},
                                   {"abcorr", "NONE"},
                                   {"et", epoch_et + time_s}};
      srsp_status state_status = SRSP_OK;
      const json result = call("ephemeris.state", request_ephemeris, &state_status);
      if (state_status != SRSP_OK || !result.contains("position_m") ||
          !result.contains("velocity_m_s")) {
        if (provider_error != nullptr) {
          *provider_error = err.message != nullptr ? err.message : "plugin state failed";
        }
        return false;
      }
      for (int axis = 0; axis < 3; ++axis) {
        out->position_m[axis] = result["position_m"][axis].get<double>();
        out->velocity_m_s[axis] = result["velocity_m_s"][axis].get<double>();
      }
      return true;
    });
    expect(world.has_ephemeris_provider(), "World accepts the plugin-backed ephemeris provider");
    srsp::core::WorldEntity probe;
    probe.id = "entity/spice-probe";
    probe.position_m = {7.0e6, 0.0, 0.0};
    probe.velocity_m_s = {0.0, 7500.0, 0.0};
    const bool added = world.add_entity(probe, &world_error);
    expect(added, "World adds the SPICE probe entity");
    bool stepped = added;
    for (int i = 0; i < 10 && stepped; ++i) {
      stepped = world.step(1.0, &world_error);
    }
    expect(stepped, "World steps 10 s with the plugin-backed ephemeris");
    const auto* after_probe = world.find("entity/spice-probe");
    expect(after_probe != nullptr && std::isfinite(after_probe->position_m[0]),
           "SPICE-driven World state stays finite");
    expect(provider_calls == 30, "World calls the provider for SUN/EARTH/MOON once per step");
    if (after_probe != nullptr) {
      std::printf("  World with SPICE provider: position_m=%.6e %.6e %.6e\n",
                  after_probe->position_m[0], after_probe->position_m[1],
                  after_probe->position_m[2]);
    }
  }

  return failures == 0 ? 0 : 1;
}
