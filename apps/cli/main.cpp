/**
 * @file main.cpp
 * @brief srsp-cli: minimal kernel entry point for M0 verification.
 *
 * Commands:
 *   srsp-cli version
 *   srsp-cli demo --transport inproc|sidecar --plugin <path> [--method <name>] [--lock <file>]
 * [--trust <level>]
 *
 * The sidecar transport is reserved for M0 stage 3 and currently reports
 * SRSP_E_UNSUPPORTED without pretending to work.
 */
#include <srsp/bridge/transport.hpp>
#include <srsp/core/plugin_host.hpp>
#include <srsp/core/trust.hpp>
#include <srsp/core/world.hpp>
#include <srsp/core_api.h>
#include <srsp/dynamics/assembly_dynamics.hpp>
#include <srsp/model/component.hpp>
#include <srsp/record/lockfile.hpp>
#include <srsp/record/mcap.hpp>
#include <srsp/record/replay.hpp>
#include <srsp/record/run_metadata.hpp>

#include <fstream>

#include "command_line.hpp"
#include "plugin_package.hpp"

#if defined(SRSP_HAVE_RECORD)
#include <srsp/record/mcap.hpp>

#include <filesystem>
#endif

#if defined(SRSP_HAVE_SOLVER)
#include <srsp/dynamics/rigid_body.hpp>
#include <srsp/model/srm.hpp>
#endif

#if defined(SRSP_HAVE_SIDECAR)
#include <srsp/bridge/sidecar_host.hpp>
#include <srsp/bridge/sidecar_process.hpp>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>

#if defined(_WIN32)
#include <malloc.h>
#endif

namespace {

/// Exit code for a command that is recognised but not implemented yet.
constexpr int kExitUnsupported = 3;
/// Exit code for a failed plugin operation.
constexpr int kExitFailure = 2;

srsp_str to_str(const std::string& text) {
  srsp_str result{};
  result.data = text.data();
  result.size = text.size();
  return result;
}

void print_usage() {
  std::fputs(
      "usage:\n"
      "  srsp-cli version\n"
      "  srsp-cli component validate <manifest.json>\n"
      "  srsp-cli plugin install <pkg> [--allow-unsigned] [--public-key <file>]\n"
      "  srsp-cli plugin list|rollback|enable <id> <version> [--install-root <dir>]\n"
      "  srsp-cli world [--steps N] [--dt S] [--record <mcap>] [--wheel-torque N] "
      "[--wheel-max-momentum N] [--spice-manifest <plugin.json> --spice-kernels <lsk;spk>] "
      "[--spice-et0 S] [--spice-observer <id>] [--spice-frame <frame>] [--spice-abcorr <mode>]\n"
      "  srsp-cli soak --plugin <path> [--minutes N] [--sleep-ms N] [--workload ping|step|record] "
      "[--integrator rk4|semi] "
      "[--model <srm>]\n"
      "  srsp-cli demo --transport inproc|sidecar --plugin <path> [--method <name>] [--lock "
      "<file>] [--trust <level>]\n"
      "  srsp-cli supervise --plugin <path> --sidecar-exe <path> [--sidecar-script <py>] "
      "[--checks N] [--interval-ms N] [--max-restarts N] [--backoff-ms N] "
      "[--kill-once-after-checks N] [--method <name>]\n",
      stderr);
}

/// @return The value following @p name, or an empty string.
std::string option_value(const std::vector<std::string>& args, const std::string& name) {
  for (size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] == name) {
      return args[i + 1];
    }
  }
  return {};
}

int run_version() {
  std::printf("srsp-cli 0.1.0 (ABI %d.%d, plugin api %d)\n", static_cast<int>(SRSP_ABI_MAJOR),
              static_cast<int>(SRSP_ABI_MINOR), static_cast<int>(sizeof(srsp_plugin_v1)));
  return 0;
}

#if defined(SRSP_HAVE_SIDECAR)
/** @brief Random handshake token for one sidecar instance. */
std::string make_token() {
  std::random_device device;
  char buffer[40];
  std::snprintf(buffer, sizeof(buffer), "%08x%08x%08x%08x", device(), device(), device(), device());
  return buffer;
}

/** @brief Launches a sidecar, invokes @p method over gRPC and prints the reply. */
namespace {

/// Reads a whole text file; returns empty on failure.
std::string read_text_file(const std::string& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return std::string();
  }
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

/// Verifies the loaded plugin against an `id@version#schema#api` lock line.
namespace {

/// Reads the trust level from --trust, else from the manifest's trust_level,
/// else defaults to managed (T1).
std::string trust_from_args(const std::vector<std::string>& args, bool* ok) {
  *ok = true;
  const std::string explicit_trust = option_value(args, "--trust");
  if (!explicit_trust.empty()) {
    return explicit_trust;
  }
  const std::string manifest = option_value(args, "--manifest");
  if (manifest.empty()) {
    return "managed";
  }
  const std::string text = read_text_file(manifest);
  if (text.empty()) {
    *ok = false;
    return {};
  }
  const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
  if (document.is_discarded() || !document.is_object()) {
    *ok = false;
    return {};
  }
  const int level = document.value("trust_level", 1);
  switch (level) {
    case 0:
      return "builtin";
    case 1:
      return "managed";
    case 2:
      return "isolated";
    case 3:
      return "development";
    default:
      *ok = false;
      return {};
  }
}

}  // namespace
bool verify_plugin_pin(srsp_context* ctx, const std::string& lock_path, std::string* error) {
  const std::string text = read_text_file(lock_path);
  if (text.empty()) {
    *error = "lock file is missing or empty: " + lock_path;
    return false;
  }
  srsp_buffer identity{};
  srsp_error err{};
  if (srsp_plugin_identity(ctx, &identity, &err) != SRSP_OK) {
    *error = "cannot read plugin identity";
    return false;
  }
  const std::string identity_text(reinterpret_cast<const char*>(identity.data),
                                  static_cast<std::size_t>(identity.size));
  srsp_buffer_release(ctx, &identity);

  const std::size_t first = identity_text.find('|');
  const std::size_t second =
      first == std::string::npos ? std::string::npos : identity_text.find('|', first + 1);
  if (first == std::string::npos || second == std::string::npos) {
    *error = "plugin identity is malformed";
    return false;
  }
  const std::string id = identity_text.substr(0, first);
  const std::string version = identity_text.substr(first + 1, second - first - 1);

  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t end = text.find('\n', start);
    const std::string line =
        text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    start = end == std::string::npos ? text.size() : end + 1;
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::size_t at = line.find('@');
    if (at == std::string::npos || line.substr(0, at) != id) {
      continue;
    }
    const std::string locked_version = line.substr(at + 1, line.find('#', at) - at - 1);
    if (locked_version != version) {
      *error = "plugin '" + id + "' version " + version + " does not match the lock (" +
               locked_version + ")";
      return false;
    }
    return true;
  }
  *error = "plugin '" + id + "' is not pinned by the lock";
  return false;
}

}  // namespace

int run_sidecar_demo(const std::vector<std::string>& args) {
  const std::string plugin_path = option_value(args, "--plugin");
  const std::string sidecar_exe = option_value(args, "--sidecar-exe");
  const std::string method =
      option_value(args, "--method").empty() ? "core.ping" : option_value(args, "--method");
  if (plugin_path.empty()) {
    std::fputs("error: --plugin <path> is required for the sidecar transport\n", stderr);
    return kExitFailure;
  }
  if (sidecar_exe.empty()) {
    std::fputs(
        "error: --sidecar-exe <path> is required for the sidecar "
        "transport\n",
        stderr);
    return kExitFailure;
  }

  const std::string token = make_token();
  const std::string sidecar_script = option_value(args, "--sidecar-script");
  const bool restart_enabled = option_value(args, "--no-restart").empty();
  const std::string retries_text = option_value(args, "--retries");
  const std::string heartbeat_text = option_value(args, "--heartbeat-ms");
  const int heartbeat_ms = heartbeat_text.empty() ? 0 : std::atoi(heartbeat_text.c_str());
  const int max_attempts = retries_text.empty() ? 3 : std::max(1, std::atoi(retries_text.c_str()));
  std::vector<std::string> child_args;
  if (!sidecar_script.empty()) {
    child_args.push_back(sidecar_script);
  }
  child_args.insert(child_args.end(), {"--port", "0", "--token", token, "--plugin", plugin_path});

  srsp::bridge::SidecarProcess child;

  // Launches the sidecar and returns its bound address, or an empty string.
  const auto launch = [&]() -> std::string {
    if (!child.start(sidecar_exe, child_args)) {
      return {};
    }
    std::string line;
    if (!child.read_line(&line, 10000) || line.rfind("READY ", 0) != 0) {
      child.terminate();
      child.wait();
      return {};
    }
    return "127.0.0.1:" + line.substr(6);
  };

  std::string address = launch();
  if (address.empty()) {
    std::fprintf(stderr, "error: could not start sidecar '%s'\n", sidecar_exe.c_str());
    return kExitFailure;
  }

  int result = kExitFailure;
  for (int attempt = 0; attempt < max_attempts; ++attempt) {
    srsp::bridge::SidecarHost client(address, token, 5000);
    srsp_error err{};
    if (client.connect(&err) != SRSP_OK) {
      std::fprintf(stderr, "error: sidecar handshake failed: %s\n",
                   err.message != nullptr ? err.message : "unknown");
    } else if (heartbeat_ms > 0 && !client.ping(0)) {
      std::fputs("error: sidecar heartbeat failed\n", stderr);
      client.shutdown();
    } else {
      std::string payload;
      std::atomic<bool> heartbeat_failed{false};
      std::atomic<bool> finished{false};
      std::thread monitor;
      if (heartbeat_ms > 0) {
        monitor = std::thread([&]() {
          while (!finished.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(heartbeat_ms));
            if (finished.load()) {
              break;
            }
            if (!client.ping(0)) {
              heartbeat_failed.store(true);
              break;
            }
          }
        });
      }
      const srsp_status status = client.invoke(method, std::string{}, &payload, &err);
      finished.store(true);
      if (monitor.joinable()) {
        monitor.join();
      }
      client.shutdown();
      if (status == SRSP_OK && !heartbeat_failed.load()) {
        std::printf("%s\n", payload.c_str());
        result = 0;
        break;
      }
      if (heartbeat_failed.load()) {
        std::fputs("error: sidecar heartbeat failed during the call\n", stderr);
      } else {
        std::fprintf(stderr, "error: sidecar call '%s' failed: %s\n", method.c_str(),
                     err.message != nullptr ? err.message : "unknown");
      }
    }

    if (!restart_enabled || attempt + 1 >= max_attempts) {
      break;
    }
    const int backoff_ms = 100 << attempt;
    std::fprintf(stderr, "info: restarting the sidecar (attempt %d, backoff %d ms)\n", attempt + 2,
                 backoff_ms);
    child.terminate();
    child.wait();
    std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
    address = launch();
    if (address.empty()) {
      std::fputs("error: could not restart the sidecar\n", stderr);
      break;
    }
  }

  child.terminate();
  child.wait();
  return result;
}
// E4: resident supervisor. Keeps one sidecar alive, probes it and restarts
// with exponential backoff; --checks bounds the loop for automated tests.
std::sig_atomic_t g_supervisor_stop = 0;
void supervisor_stop_handler(int) {
  g_supervisor_stop = 1;
}

int run_supervise(const std::vector<std::string>& args) {
  const std::string plugin_path = option_value(args, "--plugin");
  const std::string sidecar_exe = option_value(args, "--sidecar-exe");
  const std::string sidecar_script = option_value(args, "--sidecar-script");
  const std::string method =
      option_value(args, "--method").empty() ? "core.ping" : option_value(args, "--method");
  const std::string checks_text = option_value(args, "--checks");
  const int checks_target = checks_text.empty() ? 0 : std::atoi(checks_text.c_str());
  const std::string interval_text = option_value(args, "--interval-ms");
  const int interval_ms =
      interval_text.empty() ? 500 : std::max(1, std::atoi(interval_text.c_str()));
  const std::string restart_text = option_value(args, "--max-restarts");
  const int max_restarts = restart_text.empty() ? 3 : std::max(0, std::atoi(restart_text.c_str()));
  const std::string backoff_text = option_value(args, "--backoff-ms");
  const int base_backoff_ms =
      backoff_text.empty() ? 100 : std::max(1, std::atoi(backoff_text.c_str()));
  const std::string kill_text = option_value(args, "--kill-once-after-checks");
  const int kill_after_checks = kill_text.empty() ? 0 : std::atoi(kill_text.c_str());
  if (plugin_path.empty() || sidecar_exe.empty()) {
    std::fputs("error: supervise needs --plugin <path> and --sidecar-exe <path>\n", stderr);
    return kExitFailure;
  }

  const std::string token = make_token();
  std::vector<std::string> child_args;
  if (!sidecar_script.empty()) {
    child_args.push_back(sidecar_script);
  }
  child_args.insert(child_args.end(), {"--port", "0", "--token", token, "--plugin", plugin_path});

  srsp::bridge::SidecarProcess child;
  const auto launch = [&]() -> std::string {
    if (!child.start(sidecar_exe, child_args)) {
      return {};
    }
    std::string line;
    if (!child.read_line(&line, 10000) || line.rfind("READY ", 0) != 0) {
      child.terminate();
      child.wait();
      return {};
    }
    return "127.0.0.1:" + line.substr(6);
  };

  std::string address = launch();
  if (address.empty()) {
    std::fprintf(stderr, "error: could not start sidecar: %s\n", sidecar_exe.c_str());
    return kExitFailure;
  }

  g_supervisor_stop = 0;
  std::signal(SIGINT, supervisor_stop_handler);
  int checks = 0;
  int restarts = 0;
  bool killed_once = false;
  bool success = false;
  std::chrono::steady_clock::time_point recovery_started{};
  bool recovery_pending = false;

  std::unique_ptr<srsp::bridge::SidecarHost> client;
  while (!g_supervisor_stop && (checks_target <= 0 || checks < checks_target)) {
    bool ok = false;
    if (!client) {
      client = std::make_unique<srsp::bridge::SidecarHost>(address, token, 5000);
      srsp_error connect_error{};
      if (client->connect(&connect_error) != SRSP_OK) {
        client.reset();
      }
    }
    if (client && client->ping(static_cast<std::uint64_t>(checks))) {
      std::string payload;
      srsp_error invoke_error{};
      ok = client->invoke(method, std::string{}, &payload, &invoke_error) == SRSP_OK;
    }
    if (ok) {
      ++checks;
      if (checks_target > 0 && checks >= checks_target) {
        success = true;
        break;
      }
      if (kill_after_checks > 0 && !killed_once && checks >= kill_after_checks) {
        killed_once = true;
        std::fprintf(stderr, "info: injecting sidecar kill after %d checks\n", checks);
      } else {
        if (recovery_pending) {
          const auto recovered_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - recovery_started)
                                        .count();
          std::printf("supervise recovered_ms=%lld\n", static_cast<long long>(recovered_ms));
          recovery_pending = false;
        }
        std::printf("supervise check=%d ok\n", checks);
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
        continue;
      }
    }
    if (restarts >= max_restarts) {
      std::fputs("error: supervise restart limit reached\n", stderr);
      break;
    }
    ++restarts;
    recovery_started = std::chrono::steady_clock::now();
    recovery_pending = true;
    const int backoff_ms = base_backoff_ms << std::min(restarts - 1, 5);
    client.reset();
    child.terminate();
    child.wait();
    std::fprintf(stderr, "info: supervise restart=%d backoff=%d ms\n", restarts, backoff_ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
    address = launch();
    if (address.empty()) {
      std::fputs("error: could not restart the sidecar\n", stderr);
      break;
    }
  }
  if (client) {
    client->shutdown();
    client.reset();
  }
  child.terminate();
  child.wait();
  if (checks_target <= 0 && g_supervisor_stop) {
    success = true;
  }
  std::printf("supervise checks=%d restarts=%d result=%s\n", checks, restarts,
              success ? "OK" : "FAILED");
  return success ? 0 : kExitFailure;
}

#endif  // SRSP_HAVE_SIDECAR

/// Long-running loop used by the soak test: keeps the context and plugin
/// loaded while repeating one call, so leaks show up over time.
int run_soak(const std::vector<std::string>& args) {
  const std::string plugin_path = option_value(args, "--plugin");
  const std::string minutes_text = option_value(args, "--minutes");
  const std::string sleep_text = option_value(args, "--sleep-ms");
  const std::string workload =
      option_value(args, "--workload").empty() ? "ping" : option_value(args, "--workload");
  const std::string trust_name =
      option_value(args, "--trust").empty() ? "managed" : option_value(args, "--trust");
  const std::string lock_path = option_value(args, "--lock");
  srsp::core::TrustLevel trust_level = srsp::core::TrustLevel::kManaged;
  if (trust_name == "builtin") {
    trust_level = srsp::core::TrustLevel::kBuiltin;
  } else if (trust_name == "managed") {
    trust_level = srsp::core::TrustLevel::kManaged;
  } else if (trust_name == "isolated") {
    trust_level = srsp::core::TrustLevel::kIsolated;
  } else if (trust_name != "development") {
    std::fprintf(stderr, "error: unknown trust level '%s'\n", trust_name.c_str());
    return kExitFailure;
  } else {
    trust_level = srsp::core::TrustLevel::kDevelopment;
  }
  if (!srsp::core::allows_in_process(trust_level)) {
    std::fprintf(stderr, "error: trust level '%s' is sidecar-only; use --transport sidecar\n",
                 trust_name.c_str());
    return kExitUnsupported;
  }

  const std::string integrator_name =
      option_value(args, "--integrator").empty() ? "rk4" : option_value(args, "--integrator");
  if (integrator_name != "rk4" && integrator_name != "semi") {
    std::fprintf(stderr, "error: unknown integrator '%s' (rk4|semi)\n", integrator_name.c_str());
    return kExitFailure;
  }
  const srsp::dynamics::IntegratorKind integrator_kind =
      integrator_name == "semi" ? srsp::dynamics::IntegratorKind::kSemiImplicit
                                : srsp::dynamics::IntegratorKind::kRk4;
  const std::string model_path = option_value(args, "--model");
  const double minutes = minutes_text.empty() ? 1.0 : std::stod(minutes_text);
  const int sleep_ms = sleep_text.empty() ? 5 : std::stoi(sleep_text);

  if (plugin_path.empty()) {
    std::fputs("error: --plugin <path> is required for soak\n", stderr);
    return kExitFailure;
  }
  if (minutes <= 0.0) {
    std::fputs("error: --minutes must be positive\n", stderr);
    return kExitFailure;
  }

  srsp_error err{};
  srsp_context_config config{};
  config.struct_size = sizeof(srsp_context_config);
  config.flags = SRSP_CTX_FLAG_HEADLESS;
  // The selection lives in the one runtime configuration entry (docs/02 15.1).
  config.integrator = integrator_name == "semi" ? 1u : 0u;

  srsp_context* ctx = nullptr;
  if (srsp_context_create(&config, &ctx, &err) != SRSP_OK) {
    std::fprintf(stderr, "error: context create failed: %s\n",
                 err.message != nullptr ? err.message : "unknown");
    return kExitFailure;
  }
  // A1: the effective selection is what the runtime reports, not the parsed
  // argument; record tags and the dynamics object both derive from it.
  srsp_context_config effective{};
  effective.struct_size = sizeof(srsp_context_config);
  if (srsp_context_get_config(ctx, &effective, &err) != SRSP_OK) {
    std::fprintf(stderr, "error: cannot read back runtime configuration\n");
    srsp_context_destroy(ctx);
    return kExitFailure;
  }
  const bool effective_semi = effective.integrator == 1u;
  if (effective_semi != (integrator_name == "semi")) {
    std::fprintf(stderr, "error: integrator selection did not round-trip\n");
    srsp_context_destroy(ctx);
    return kExitFailure;
  }

  if (srsp_load_plugin(ctx, to_str(plugin_path), &err) != SRSP_OK) {
    std::fprintf(stderr, "error: load failed: %s\n",
                 err.message != nullptr ? err.message : "unknown");
    srsp_context_destroy(ctx);
    return kExitFailure;
  }
  if (!lock_path.empty()) {
    std::string pin_error;
    if (!verify_plugin_pin(ctx, lock_path, &pin_error)) {
      std::fprintf(stderr, "error: plugin pin rejected: %s\n", pin_error.c_str());
      srsp_unload_plugin(ctx, &err);
      srsp_context_destroy(ctx);
      return kExitFailure;
    }
  }

  // Identity of the loaded plugin, used to build the replay lock (B3).
  std::string plugin_identity;
  {
    srsp_buffer identity{};
    if (srsp_plugin_identity(ctx, &identity, &err) == SRSP_OK) {
      plugin_identity.assign(reinterpret_cast<const char*>(identity.data), identity.size);
      srsp_buffer_release(ctx, &identity);
    }
  }
  std::string plugin_lock_text;
  {
    const std::size_t first = plugin_identity.find('|');
    const std::size_t second =
        first == std::string::npos ? std::string::npos : plugin_identity.find('|', first + 1);
    if (first != std::string::npos && second != std::string::npos) {
      srsp::record::PluginLockEntry entry;
      entry.id = plugin_identity.substr(0, first);
      entry.version = plugin_identity.substr(first + 1, second - first - 1);
      entry.api_major = static_cast<std::uint32_t>(std::stoul(plugin_identity.substr(second + 1)));
      plugin_lock_text = srsp::record::canonical_plugin_lock({entry});
    }
  }

  if (workload == "step") {
#if defined(SRSP_HAVE_RECORD)
#include <srsp/record/mcap.hpp>

#include <filesystem>
#endif

#if defined(SRSP_HAVE_SOLVER)
    const std::string path = model_path.empty() ? "examples/models/arm6.srm.json" : model_path;
    const auto loaded = srsp::model::load_from_file(path);
    if (!loaded.ok()) {
      std::fprintf(stderr, "error: cannot load model %s\n", path.c_str());
      srsp_unload_plugin(ctx, nullptr);
      srsp_context_destroy(ctx);
      return kExitFailure;
    }
    srsp::dynamics::RigidBodyDynamics dynamics(loaded.model);
    dynamics.set_integrator(effective_semi ? srsp::dynamics::IntegratorKind::kSemiImplicit
                                           : srsp::dynamics::IntegratorKind::kRk4);
    if ((dynamics.integrator() == srsp::dynamics::IntegratorKind::kSemiImplicit) !=
        effective_semi) {
      std::fprintf(stderr, "error: dynamics is not using the configured integrator\n");
      srsp_context_destroy(ctx);
      return kExitFailure;
    }
    Eigen::VectorXd q = dynamics.neutral_configuration();
    Eigen::VectorXd v = Eigen::VectorXd::Zero(dynamics.nv());
    const Eigen::VectorXd tau = Eigen::VectorXd::Zero(dynamics.nv());
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration<double>(minutes * 60.0);
    std::uint64_t steps = 0;
    auto next_report = start + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
      dynamics.step(&q, &v, tau, 1e-3);
      ++steps;
      if (sleep_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_report) {
        const double elapsed = std::chrono::duration<double>(now - start).count();
        std::printf("SOAK elapsed=%.1fs steps=%llu\n", elapsed,
                    static_cast<unsigned long long>(steps));
        std::fflush(stdout);
        next_report = now + std::chrono::seconds(30);
      }
    }
    srsp_unload_plugin(ctx, nullptr);
    srsp_context_destroy(ctx);
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("SUMMARY elapsed=%.1fs steps=%llu failures=0\n", elapsed,
                static_cast<unsigned long long>(steps));
    return 0;
#else
    std::fputs("error: this build has no solver support (--workload step)\n", stderr);
    srsp_unload_plugin(ctx, nullptr);
    srsp_context_destroy(ctx);
    return kExitUnsupported;
#endif
  }

  if (workload == "record") {
#if defined(SRSP_HAVE_RECORD)
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "srsp_soak_record.mcap";
    std::vector<std::uint8_t> payload(256, 0x5A);
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration<double>(minutes * 60.0);
    std::uint64_t files = 0;
    auto next_report = start + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
      srsp::record::McapWriter writer;
      if (writer.open(path.string(), "srsp.soak")) {
        const auto schema = writer.add_schema("srsp.state/1", "raw-f64", "{}");
        srsp::record::RunMetadata run;
        run.integrator = effective_semi ? srsp::record::IntegratorTag::kSemiImplicit
                                        : srsp::record::IntegratorTag::kRk4;
        run.compiler = SRSP_BUILD_COMPILER;
        run.build_flags = SRSP_BUILD_FLAGS;
        run.plugin_lock = plugin_lock_text;
        std::map<std::string, std::string> metadata{{"schema_hash", "soak"}, {"abi", "1"}};
        for (const auto& [key, value] : srsp::record::run_metadata_map(run)) {
          metadata[key] = value;
        }
        const auto channel = writer.add_channel(schema, "sim.state", "raw-f64", metadata);
        for (int i = 0; i < 32; ++i) {
          writer.write_message(channel, static_cast<std::uint64_t>(i),
                               1000ull * static_cast<std::uint64_t>(i), payload.data(),
                               payload.size());
        }
        writer.close();
        ++files;
      }
      if (std::getenv("SRSP_KEEP_MCAP") == nullptr) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
      }
      if (sleep_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_report) {
        const double elapsed = std::chrono::duration<double>(now - start).count();
        std::printf("SOAK elapsed=%.1fs recordings=%llu\n", elapsed,
                    static_cast<unsigned long long>(files));
        std::fflush(stdout);
        next_report = now + std::chrono::seconds(30);
      }
    }
    srsp_unload_plugin(ctx, nullptr);
    srsp_context_destroy(ctx);
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("SUMMARY elapsed=%.1fs recordings=%llu failures=0\n", elapsed,
                static_cast<unsigned long long>(files));
    return 0;
#else
    std::fputs("error: this build has no recording support (--workload record)\n", stderr);
    srsp_unload_plugin(ctx, nullptr);
    srsp_context_destroy(ctx);
    return kExitUnsupported;
#endif
  }

  const auto start = std::chrono::steady_clock::now();
  const auto deadline = start + std::chrono::duration<double>(minutes * 60.0);
  std::uint64_t iterations = 0;
  std::uint64_t failures = 0;
  auto next_report = start + std::chrono::seconds(30);

  while (std::chrono::steady_clock::now() < deadline) {
    srsp_buffer response{};
    if (srsp_plugin_call(ctx, srsp_str{}, to_str("core.ping"), srsp_bytes{}, &response, &err) ==
        SRSP_OK) {
      srsp_buffer_release(ctx, &response);
    } else {
      ++failures;
    }
    ++iterations;
    if (sleep_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_report) {
      const double elapsed = std::chrono::duration<double>(now - start).count();
      std::printf("SOAK elapsed=%.1fs iterations=%llu failures=%llu\n", elapsed,
                  static_cast<unsigned long long>(iterations),
                  static_cast<unsigned long long>(failures));
      std::fflush(stdout);
      next_report = now + std::chrono::seconds(30);
    }
  }

  srsp_unload_plugin(ctx, nullptr);
  srsp_context_destroy(ctx);

  const double elapsed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("SUMMARY elapsed=%.1fs iterations=%llu failures=%llu\n", elapsed,
              static_cast<unsigned long long>(iterations),
              static_cast<unsigned long long>(failures));
  return failures == 0 ? 0 : kExitFailure;
}
int run_demo(const std::vector<std::string>& args) {
  const std::string transport = option_value(args, "--transport");
  const std::string plugin_path = option_value(args, "--plugin");
  const std::string method =
      option_value(args, "--method").empty() ? "core.ping" : option_value(args, "--method");
  const std::string lock_path = option_value(args, "--lock");

  if (transport.empty()) {
    std::fputs("error: --transport is required (inproc|sidecar)\n", stderr);
    return kExitFailure;
  }
  if (transport == "sidecar") {
#if defined(SRSP_HAVE_SIDECAR)
    return run_sidecar_demo(args);
#else
    std::fputs("error: this build does not include the gRPC sidecar bridge\n", stderr);
    return kExitUnsupported;
#endif
  }
  if (transport != "inproc") {
    std::fprintf(stderr, "error: unknown transport '%s'\n", transport.c_str());
    return kExitFailure;
  }
  if (plugin_path.empty()) {
    std::fputs("error: --plugin <path> is required for the inproc transport\n", stderr);
    return kExitFailure;
  }

  // The inproc path goes through the host-side C API on purpose: it is the
  // only consumer that proves core_api.h stays usable from a pure C surface.
  srsp_error err{};
  srsp_context_config config{};
  config.struct_size = sizeof(srsp_context_config);
  config.log = nullptr;
  config.log_user = nullptr;
  config.flags = SRSP_CTX_FLAG_HEADLESS;

  srsp_context* ctx = nullptr;
  if (srsp_context_create(&config, &ctx, &err) != SRSP_OK) {
    std::fprintf(stderr, "error: context create failed: %s\n",
                 err.message != nullptr ? err.message : "unknown");
    return kExitFailure;
  }

  int result = kExitFailure;
  std::string pin_error;
  if (srsp_load_plugin(ctx, to_str(plugin_path), &err) != SRSP_OK) {
    std::fprintf(stderr, "error: load failed: %s\n",
                 err.message != nullptr ? err.message : "unknown");
  } else if (!lock_path.empty() && !verify_plugin_pin(ctx, lock_path, &pin_error)) {
    std::fprintf(stderr, "error: plugin pin rejected: %s\n", pin_error.c_str());
    srsp_unload_plugin(ctx, &err);
  } else {
    srsp_buffer response{};
    const srsp_status status =
        srsp_plugin_call(ctx, srsp_str{}, to_str(method), srsp_bytes{}, &response, &err);
    if (status == SRSP_OK) {
      const char* text =
          response.data != nullptr ? reinterpret_cast<const char*>(response.data) : "";
      std::printf("%.*s\n", static_cast<int>(response.size), text);
      srsp_buffer_release(ctx, &response);
      result = 0;
    } else {
      std::fprintf(stderr, "error: call '%s' failed: %s\n", method.c_str(),
                   err.message != nullptr ? err.message : "unknown");
    }
    srsp_unload_plugin(ctx, nullptr);
  }

  srsp_context_destroy(ctx);
  return result;
}

}  // namespace

/// W1: validates a component manifest and reports every problem with its path.
int run_component_validate(const std::vector<std::string>& args) {
  if (args.size() < 4 || args[2] != "validate") {
    std::fprintf(stderr, "error: usage: srsp-cli component validate <manifest.json>\n");
    return kExitFailure;
  }
  std::ifstream file(args[3]);
  if (!file) {
    std::fprintf(stderr, "error: cannot read '%s'\n", args[3].c_str());
    return kExitFailure;
  }
  nlohmann::json document;
  try {
    file >> document;
  } catch (const nlohmann::json::exception& error) {
    std::fprintf(stderr, "error: invalid JSON in '%s': %s\n", args[3].c_str(), error.what());
    return kExitFailure;
  }
  srsp::model::ComponentManifest manifest{};
  std::vector<srsp::model::ComponentIssue> issues;
  if (!srsp::model::validate_component_manifest(document, &manifest, &issues)) {
    std::fprintf(stderr, "component invalid: %s\n", srsp::model::format_issues(issues).c_str());
    return kExitFailure;
  }
  std::printf("component valid: kind=%s id=%s version=%s capabilities=%zu\n",
              srsp::model::to_string(manifest.kind), manifest.id.c_str(), manifest.version.c_str(),
              manifest.capabilities.size());
  return 0;
}

namespace {

srsp_status SRSP_CALL cli_spice_alloc(void* /*user*/, uint64_t size, uint64_t /*alignment*/,
                                      void** out) {
  if (out == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  *out = std::malloc(static_cast<size_t>(size == 0 ? 1 : size));
  return *out != nullptr ? SRSP_OK : SRSP_E_OUT_OF_MEMORY;
}

void SRSP_CALL cli_spice_free(void* /*user*/, void* pointer) {
  std::free(pointer);
}

srsp_host_v1 cli_spice_services() {
  srsp_host_v1 services{};
  services.struct_size = sizeof(srsp_host_v1);
  services.alloc = cli_spice_alloc;
  services.free = cli_spice_free;
  return services;
}

std::vector<std::string> split_semicolon_list(const std::string& text) {
  std::vector<std::string> values;
  std::string current;
  for (const char character : text) {
    if (character == ';') {
      if (!current.empty()) {
        values.push_back(current);
      }
      current.clear();
    } else {
      current.push_back(character);
    }
  }
  if (!current.empty()) {
    values.push_back(current);
  }
  return values;
}

}  // namespace

/// W3.5: steps a two-entity world, notifies the subscriber and optionally records.
int run_world(const std::vector<std::string>& args) {
  int steps = 100;
  double dt = 0.01;
  std::string record_path;
  std::string model_path;
  std::string law = "none";
  double target = 0.0;
  std::string celestial_path;
  bool absolute_translation = false;
  double wheel_torque = 0.0;
  double wheel_max_momentum = 0.0;
  std::string spice_manifest;
  std::string spice_kernels_text;
  double spice_et0 = 0.0;
  std::string spice_observer = "EARTH";
  std::string spice_frame = "J2000";
  std::string spice_abcorr = "NONE";
  for (std::size_t i = 2; i + 1 < args.size(); ++i) {
    if (args[i] == "--absolute-translation") {
      absolute_translation = true;
    } else if (args[i] == "--steps") {
      steps = std::atoi(args[i + 1].c_str());
    } else if (args[i] == "--dt") {
      dt = std::atof(args[i + 1].c_str());
    } else if (args[i] == "--record") {
      record_path = args[i + 1];
    } else if (args[i] == "--model") {
      model_path = args[i + 1];
    } else if (args[i] == "--law") {
      law = args[i + 1];
    } else if (args[i] == "--target") {
      target = std::atof(args[i + 1].c_str());
    } else if (args[i] == "--celestial") {
      celestial_path = args[i + 1];
    } else if (args[i] == "--wheel-torque") {
      wheel_torque = std::atof(args[i + 1].c_str());
    } else if (args[i] == "--wheel-max-momentum") {
      wheel_max_momentum = std::atof(args[i + 1].c_str());
    } else if (args[i] == "--spice-manifest") {
      spice_manifest = args[i + 1];
    } else if (args[i] == "--spice-kernels") {
      spice_kernels_text = args[i + 1];
    } else if (args[i] == "--spice-et0") {
      spice_et0 = std::atof(args[i + 1].c_str());
    } else if (args[i] == "--spice-observer") {
      spice_observer = args[i + 1];
    } else if (args[i] == "--spice-frame") {
      spice_frame = args[i + 1];
    } else if (args[i] == "--spice-abcorr") {
      spice_abcorr = args[i + 1];
    }
  }
  if (steps <= 0) {
    std::fprintf(stderr, "error: --steps must be positive\n");
    return kExitFailure;
  }
  if (law != "none" && law != "pid") {
    std::fprintf(stderr, "error: --law must be none or pid\n");
    return kExitFailure;
  }

  srsp::core::World world(4);
  std::string error;
  srsp::core::WorldEntity satellite;
  satellite.id = "entity/satellite";
  satellite.velocity_m_s = {1.0, 0.0, 0.0};
  satellite.wheel_max_momentum_nms = wheel_max_momentum;
  srsp::core::WorldEntity probe;
  probe.id = "entity/probe";
  probe.position_m = {10.0, 0.0, 0.0};
  probe.velocity_m_s = {-2.0, 0.0, 0.0};
  if (!world.add_entity(satellite, &error) || !world.add_entity(probe, &error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return kExitFailure;
  }

  if (wheel_torque != 0.0) {
    srsp::core::WorldCommand wheel;
    wheel.entity = "entity/satellite";
    wheel.kind = srsp::core::WorldCommandKind::kSetWheelTorque;
    wheel.value = wheel_torque;
    world.push_command(wheel);
  }

  // Optional assembly: the World delegates its step to RigidBodyDynamics.
  std::string celestial_id = "none";
  if (!celestial_path.empty()) {
    const std::string json = read_text_file(celestial_path);
    if (json.empty() || !world.add_celestial(json, &error)) {
      std::fprintf(stderr, "error: cannot load celestial %s: %s\n", celestial_path.c_str(),
                   error.c_str());
      return kExitFailure;
    }
    const srsp::core::CelestialBody* body = world.celestial(1);
    if (body == nullptr) {
      body = world.celestial(0);
    }
    if (body != nullptr) {
      celestial_id = body->id;
    }
  }

  std::unique_ptr<srsp::core::PluginHost> spice_host;
  if (!spice_manifest.empty()) {
    const std::vector<std::string> kernels = split_semicolon_list(spice_kernels_text);
    if (kernels.empty()) {
      std::fputs("error: --spice-manifest requires --spice-kernels <lsk;spk>\n", stderr);
      return kExitFailure;
    }
    spice_host = std::make_unique<srsp::core::PluginHost>(cli_spice_services());
    srsp_error plugin_error{};
    if (spice_host->load_with_manifest(spice_manifest, &plugin_error) != SRSP_OK) {
      std::fprintf(stderr, "error: cannot load SPICE plugin '%s': %s\n", spice_manifest.c_str(),
                   plugin_error.message != nullptr ? plugin_error.message : "unknown");
      spice_host.reset();
      return kExitFailure;
    }
    const nlohmann::json plugin_config{{"kernels", kernels}};
    std::string config_text = plugin_config.dump();
    const srsp_str config{config_text.data(), config_text.size()};
    if (spice_host->init(config, &plugin_error) != SRSP_OK) {
      std::fprintf(stderr, "error: cannot initialise SPICE kernels: %s\n",
                   plugin_error.message != nullptr ? plugin_error.message : "unknown");
      spice_host.reset();
      return kExitFailure;
    }
    world.set_ephemeris_provider([&](const std::string& body, double time_s,
                                     srsp::core::World::EphemerisBodyState* out,
                                     std::string* provider_error) {
      if (out == nullptr) {
        if (provider_error != nullptr) {
          *provider_error = "missing state output";
        }
        return false;
      }
      if (body == spice_observer) {
        out->position_m = {};
        out->velocity_m_s = {};
        return true;
      }
      const nlohmann::json request{{"target", body},
                                   {"observer", spice_observer},
                                   {"frame", spice_frame},
                                   {"abcorr", spice_abcorr},
                                   {"et", spice_et0 + time_s}};
      const std::string request_text = request.dump();
      const std::string method = "ephemeris.state";
      srsp_buffer response{};
      srsp_error call_error{};
      const srsp_status call_status = spice_host->call(
          srsp_str{method.data(), method.size()},
          srsp_bytes{reinterpret_cast<const uint8_t*>(request_text.data()), request_text.size()},
          &response, &call_error);
      std::string response_text;
      if (response.data != nullptr) {
        response_text.assign(reinterpret_cast<const char*>(response.data),
                             static_cast<size_t>(response.size));
        std::free(response.data);
      }
      if (call_status != SRSP_OK) {
        if (provider_error != nullptr) {
          *provider_error =
              call_error.message != nullptr ? call_error.message : "SPICE plugin call failed";
        }
        return false;
      }
      try {
        const nlohmann::json reply = nlohmann::json::parse(response_text);
        if (!reply.contains("position_m") || !reply.contains("velocity_m_s") ||
            !reply["position_m"].is_array() || reply["position_m"].size() != 3 ||
            !reply["velocity_m_s"].is_array() || reply["velocity_m_s"].size() != 3) {
          if (provider_error != nullptr) {
            *provider_error = "SPICE plugin reply missing position_m/velocity_m_s";
          }
          return false;
        }
        for (int axis = 0; axis < 3; ++axis) {
          out->position_m[static_cast<std::size_t>(axis)] =
              reply["position_m"][static_cast<std::size_t>(axis)].get<double>();
          out->velocity_m_s[static_cast<std::size_t>(axis)] =
              reply["velocity_m_s"][static_cast<std::size_t>(axis)].get<double>();
        }
        return true;
      } catch (const std::exception& exception) {
        if (provider_error != nullptr) {
          *provider_error = std::string("invalid SPICE plugin reply: ") + exception.what();
        }
        return false;
      }
    });
    std::printf("spice manifest=%s kernels=%zu observer=%s frame=%s abcorr=%s et0=%.17g\n",
                spice_manifest.c_str(), kernels.size(), spice_observer.c_str(), spice_frame.c_str(),
                spice_abcorr.c_str(), spice_et0);
  }

  std::unique_ptr<srsp::dynamics::AssemblyDynamics> assembly;
  if (!model_path.empty()) {
    const auto loaded = srsp::model::load_from_file(model_path);
    if (!loaded.ok()) {
      std::fprintf(stderr, "error: cannot load model '%s'\n", model_path.c_str());
      return kExitFailure;
    }
    assembly = std::make_unique<srsp::dynamics::AssemblyDynamics>(loaded.model);
    if (absolute_translation) {
      assembly->disable_local_translation();
    }
    if (law == "pid") {
      std::vector<double> targets(loaded.model.joints.size(), 0.0);
      if (!targets.empty()) {
        targets[0] = target;
      }
      if (!assembly->set_control_law(srsp::dynamics::ControlLaw::kPid,
                                     srsp::dynamics::PidGains{40.0, 1.0, 5.0}, targets)) {
        std::fprintf(stderr, "error: control law rejected\n");
        return kExitFailure;
      }
    }
    srsp::core::WorldEntity robot;
    robot.id = "entity/assembly";
    robot.attitude = {0.0, 0.0, 0.0, 1.0};
    if (!world.add_entity(robot, &error)) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return kExitFailure;
    }
    world.set_mover_for(
        "entity/assembly", [&assembly](srsp::core::WorldEntity* current, double step_dt,
                                       const srsp::core::Vec3& gravity, std::string* mover_error) {
          assembly->set_world_pose(srsp::core::to_world_pose(*current));
          if (!assembly->step({gravity[0], gravity[1], gravity[2]}, step_dt, mover_error)) {
            return false;
          }
          assembly->write_base(current);
          return true;
        });
    std::printf("assembly nq=%d nv=%d law=%s\n", assembly->nq(), assembly->nv(), law.c_str());
  }

  srsp::record::McapWriter writer;
  std::uint32_t channel_id = 0;
  bool recording = false;
  std::map<std::string, std::string> record_metadata{{"abi", "1"}};
  if (!record_path.empty()) {
    if (!writer.open(record_path, "srsp.world")) {
      std::fprintf(stderr, "error: cannot open '%s'\n", record_path.c_str());
      return kExitFailure;
    }
    srsp::record::RunMetadata run;
    run.integrator = srsp::record::IntegratorTag::kRk4;
    run.force_models = "none";  // The CLI world does not configure an environment.
    run.force_models = celestial_id == "none" ? "none" : "central";
    for (const auto& [key, value] : srsp::record::run_metadata_map(run)) {
      record_metadata[key] = value;
    }
    const std::uint32_t schema = writer.add_schema("srsp.world.state/1", "raw-f64", "{}");
    channel_id = writer.add_channel(schema, "sim.state", "raw-f64", record_metadata);
    recording = true;
  }

  std::uint64_t events = 0;
  std::uint64_t health_events = 0;
  std::uint32_t health_channel_id = 0;
  std::uint64_t health_sequence = 0;
  world.on_event = [&](const srsp::core::WorldEvent& event) {
    ++health_events;
    if (!recording) {
      return;
    }
    if (health_channel_id == 0) {
      const std::uint32_t health_schema = writer.add_schema("srsp.world.health/1", "json", "{}");
      health_channel_id = writer.add_channel(health_schema, "sim.health", "json", record_metadata);
    }
    const nlohmann::json payload{{"step", world.step_index()},
                                 {"kind", event.kind},
                                 {"entity", event.entity},
                                 {"value", event.value}};
    const std::string text = payload.dump();
    const auto stamp =
        static_cast<std::uint64_t>(static_cast<double>(world.step_index()) * dt * 1.0e9);
    writer.write_message(health_channel_id, ++health_sequence, stamp, text.data(), text.size());
  };
  world.on_commit = [&](const srsp::core::SnapshotId& id,
                        const std::vector<srsp::core::WorldEntity>& states) {
    ++events;
    if (recording) {
      const auto bytes = srsp::core::World::encode(states);
      const auto stamp =
          static_cast<std::uint64_t>(static_cast<double>(id.step_index) * dt * 1.0e9);
      writer.write_message(channel_id, id.step_index, stamp, bytes.data(), bytes.size());
    }
  };

  for (int i = 0; i < steps; ++i) {
    if (!world.step(dt, &error)) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return kExitFailure;
    }
  }
  if (recording) {
    writer.close();
  }
  std::printf(
      "world steps=%llu generation=%llu events=%llu entities=%zu celestial=%s record=%s "
      "health=%llu\n",
      static_cast<unsigned long long>(world.step_index()),
      static_cast<unsigned long long>(world.latest_id().generation),
      static_cast<unsigned long long>(events), world.entities().size(), celestial_id.c_str(),
      record_path.empty() ? "none" : record_path.c_str(),
      static_cast<unsigned long long>(health_events));
  return 0;
}

int run_plugin_command(const std::vector<std::string>& args) {
  if (args.size() < 3) {
    std::fputs(
        "error: usage: srsp-cli plugin list|rollback|enable <id> <version> [--install-root "
        "<dir>]\n",
        stderr);
    return kExitFailure;
  }
  const std::string sub = args[2];
  std::string install_root = option_value(args, "--install-root");
  if (install_root.empty()) {
    const char* local = std::getenv("LOCALAPPDATA");
    install_root = std::string(local != nullptr ? local : ".") + "/SRSP/plugins";
  }
  const std::filesystem::path root(install_root);
  const std::filesystem::path installed_path = root / "installed.json";
  if (sub == "list") {
    const std::string text = read_text_file(installed_path.string());
    if (text.empty()) {
      std::fputs("no plugins installed\n", stderr);
      return 0;
    }
    const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
      std::fputs("error: installed.json is invalid\n", stderr);
      return kExitFailure;
    }
    for (auto it = document.begin(); it != document.end(); ++it) {
      std::string active;
      std::string previous;
      if (it.value().is_string()) {
        active = it.value().get<std::string>();
      } else if (it.value().is_object()) {
        active = it.value().value("active", "");
        previous = it.value().value("previous", "");
      }
      std::printf("plugin %s active=%s previous=%s\n", it.key().c_str(), active.c_str(),
                  previous.empty() ? "-" : previous.c_str());
    }
    return 0;
  }
  if (sub == "install") {
    if (args.size() < 4) {
      std::fputs(
          "error: usage: srsp-cli plugin install <package.srpkg> [--allow-unsigned] "
          "[--public-key <minisign.pub>] [--install-root <dir>]\n",
          stderr);
      return kExitFailure;
    }
    const std::string package = args[3];
    const bool allow_unsigned =
        std::find(args.begin(), args.end(), "--allow-unsigned") != args.end();
    const std::string public_key = option_value(args, "--public-key");
    srsp::cli::InstalledPlugin installed;
    std::string install_error;
    if (!srsp::cli::install_plugin_package(package, install_root, allow_unsigned, public_key,
                                           &installed, &install_error)) {
      std::fprintf(stderr, "error: plugin install failed: %s\n", install_error.c_str());
      return kExitFailure;
    }
    std::printf("installed: %s %s -> %s\n", installed.id.c_str(), installed.version.c_str(),
                installed.directory.c_str());
    return 0;
  }
  if (sub == "enable") {
    if (args.size() < 5) {
      std::fputs("error: usage: srsp-cli plugin enable <id> <version> [--install-root <dir>]\n",
                 stderr);
      return kExitFailure;
    }
    const std::string id = args[3];
    const std::string version = args[4];
    if (!std::filesystem::exists(root / id / version)) {
      std::fprintf(stderr, "error: version directory is missing: %s %s\n", id.c_str(),
                   version.c_str());
      return kExitFailure;
    }
    const std::string text = read_text_file(installed_path.string());
    nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
      std::fputs("error: installed.json is invalid\n", stderr);
      return kExitFailure;
    }
    std::string active;
    if (document.contains(id)) {
      const auto& entry = document[id];
      if (entry.is_string()) {
        active = entry.get<std::string>();
      } else if (entry.is_object()) {
        active = entry.value("active", "");
      }
    }
    document[id] = nlohmann::json{{"active", version}, {"previous", active}};
    std::ofstream out(installed_path, std::ios::binary | std::ios::trunc);
    out << document.dump(2);
    std::printf("enabled: %s %s\n", id.c_str(), version.c_str());
    return 0;
  }
  if (sub == "rollback") {
    if (args.size() < 4) {
      std::fputs("error: usage: srsp-cli plugin rollback <id> [--install-root <dir>]\n", stderr);
      return kExitFailure;
    }
    const std::string id = args[3];
    const std::string text = read_text_file(installed_path.string());
    if (text.empty()) {
      std::fputs("error: installed.json is missing\n", stderr);
      return kExitFailure;
    }
    nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
    if (document.is_discarded() || !document.is_object() || !document.contains(id)) {
      std::fprintf(stderr, "error: plugin '%s' is not installed\n", id.c_str());
      return kExitFailure;
    }
    const auto& entry = document[id];
    if (!entry.is_object() || entry.value("previous", "").empty()) {
      std::fprintf(stderr, "error: plugin '%s' has no previous version\n", id.c_str());
      return kExitFailure;
    }
    const std::string active = entry.value("active", "");
    const std::string previous = entry.value("previous", "");
    if (!std::filesystem::exists(root / id / previous)) {
      std::fprintf(stderr, "error: previous version directory is missing: %s %s\n", id.c_str(),
                   previous.c_str());
      return kExitFailure;
    }
    document[id] = nlohmann::json{{"active", previous}, {"previous", active}};
    std::ofstream out(installed_path, std::ios::binary | std::ios::trunc);
    out << document.dump(2);
    std::printf("rolled back: %s %s -> %s\n", id.c_str(), active.c_str(), previous.c_str());
    return 0;
  }
  std::fprintf(stderr, "error: unknown plugin subcommand '%s' (list|rollback)\n", sub.c_str());
  return kExitFailure;
}
int main(int argc, char** argv) {
  std::vector<std::string> args;
  args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (args.size() < 2) {
    print_usage();
    return kExitFailure;
  }

  const std::string& command = args[1];

  // Trust is a global selection: a sidecar-only plugin must not reach an
  // in-process path, whatever command was given (central trust check).
  {
    bool trust_ok = true;
    const std::string trust_arg = trust_from_args(args, &trust_ok);
    if (!trust_ok) {
      std::fputs("error: cannot read the plugin manifest trust_level\n", stderr);
      return kExitFailure;
    }
    const std::string transport_arg = option_value(args, "--transport");
    if ((trust_arg == "isolated" || trust_arg == "development") && transport_arg != "sidecar") {
      std::fprintf(stderr, "error: trust level '%s' is sidecar-only; use --transport sidecar\n",
                   trust_arg.c_str());
      return kExitUnsupported;
    }
    if (!trust_arg.empty() && trust_arg != "builtin" && trust_arg != "managed" &&
        !((trust_arg == "isolated" || trust_arg == "development") && transport_arg == "sidecar")) {
      std::fprintf(stderr, "error: unknown trust level '%s'\n", trust_arg.c_str());
      return kExitFailure;
    }
  }
  if (command == "lock") {
    const std::string* path_ptr = nullptr;
    if (!srsp::cli::require_positional(args, 0, "lock", "a recording path", &path_ptr)) {
      return kExitFailure;
    }
    const std::string& path = *path_ptr;
    srsp::record::McapReader reader;
    if (!reader.open(path) || reader.channels().empty()) {
      std::fprintf(stderr, "error: cannot read recording '%s'\n", path.c_str());
      return kExitFailure;
    }
    const auto lock = srsp::record::lock_from_metadata(reader.channels().front().metadata);
    const std::string out =
        option_value(args, "--out").empty() ? path + ".lock" : option_value(args, "--out");
    std::ofstream file(out, std::ios::trunc);
    if (!file) {
      std::fprintf(stderr, "error: cannot write '%s'\n", out.c_str());
      return kExitFailure;
    }
    file << srsp::record::serialize_lock(lock);
    std::printf("lock written=%s keys=%zu\n", out.c_str(), lock.size());
    return 0;
  }

  if (command == "replay-check") {
    const std::string* path_ptr = nullptr;
    if (!srsp::cli::require_positional(args, 0, "replay-check", "a recording path", &path_ptr)) {
      return kExitFailure;
    }
    const std::string& path = *path_ptr;
    srsp::record::McapReader reader;
    if (!reader.open(path)) {
      std::fprintf(stderr, "error: cannot open '%s'\n", path.c_str());
      return kExitFailure;
    }
    const auto decision = srsp::record::verify_recording(reader.channels());
    if (!decision.allowed) {
      std::printf("replay allowed=no reason=%s\n", decision.reason.c_str());
      return kExitFailure;
    }
    const std::string lock_path = option_value(args, "--lock");
    if (lock_path.empty()) {
      std::printf("replay allowed=yes lock=unchecked\n");
      return 0;
    }
    std::ifstream file(lock_path);
    if (!file) {
      std::fprintf(stderr, "error: cannot read lock '%s'\n", lock_path.c_str());
      return kExitFailure;
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    const auto expected = srsp::record::parse_lock(text);
    const auto recorded = srsp::record::lock_from_metadata(reader.channels().front().metadata);
    std::string key;
    if (!srsp::record::lock_matches(recorded, expected, &key)) {
      std::printf("replay allowed=no key=%s recorded=%s expected=%s\n", key.c_str(),
                  recorded.count(key) != 0u ? recorded.at(key).c_str() : "<none>",
                  expected.at(key).c_str());
      return kExitFailure;
    }
    std::printf("replay allowed=yes lock=matched keys=%zu\n", expected.size());
    return 0;
  }

  if (command == "inspect") {
    const std::string* path_ptr = nullptr;
    if (!srsp::cli::require_positional(args, 0, "inspect", "a recording path", &path_ptr)) {
      return kExitFailure;
    }
    const std::string& path = *path_ptr;
    srsp::record::McapReader reader;
    if (!reader.open(path)) {
      std::fprintf(stderr, "error: cannot open '%s'\n", path.c_str());
      return kExitFailure;
    }
    const auto decision = srsp::record::verify_recording(reader.channels());
    std::printf("channels=%zu\n", reader.channels().size());
    for (const auto& channel : reader.channels()) {
      std::printf("channel topic=%s encoding=%s\n", channel.topic.c_str(),
                  channel.message_encoding.c_str());
      for (const auto& [key, value] : channel.metadata) {
        std::printf("  metadata %s=%s\n", key.c_str(), value.c_str());
      }
    }
    std::size_t health_messages = 0;
    for (const auto& channel : reader.channels()) {
      if (channel.topic != "sim.health") {
        continue;
      }
      for (const auto& message : reader.messages()) {
        if (message.channel_id == channel.id) {
          ++health_messages;
        }
      }
    }
    if (health_messages > 0) {
      std::printf("health_messages=%zu\n", health_messages);
    }
    std::printf("replay allowed=%s read_only=%s reason=%s\n", decision.allowed ? "yes" : "no",
                decision.read_only ? "yes" : "no",
                decision.reason.empty() ? "<none>" : decision.reason.c_str());
    return decision.allowed ? 0 : kExitFailure;
  }

  if (command == "component") {
    return run_component_validate(args);
  }
  if (command == "world") {
    return run_world(args);
  }
  if (command == "plugin") {
    return run_plugin_command(args);
  }
  if (command == "version") {
    return run_version();
  }
  if (command == "demo") {
    return run_demo(args);
  }
  if (command == "supervise") {
#if defined(SRSP_HAVE_SIDECAR)
    return run_supervise(args);
#else
    std::fputs("error: this build does not include the gRPC sidecar bridge\n", stderr);
    return kExitUnsupported;
#endif
  }
  if (command == "soak") {
    return run_soak(args);
  }
  if (command == "--help" || command == "-h" || command == "help") {
    print_usage();
    return 0;
  }

  std::fprintf(stderr, "error: unknown command '%s'\n", command.c_str());
  print_usage();
  return kExitFailure;
}
