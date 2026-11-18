/**
 * @file control.hpp
 * @brief W6.6: control laws and the actuator allocation matrix.
 *
 * A control law produces one command per actuator; the allocation matrix maps
 * those commands to a generalised force. The matrix is a precomputed snapshot of
 * `actuator_force(q, e_i)`, so applying commands is one matrix-vector product
 * and stays bit-identical to calling actuator_force directly.
 */
#ifndef SRSP_DYNAMICS_CONTROL_HPP
#define SRSP_DYNAMICS_CONTROL_HPP

#include <srsp/dynamics/rigid_body.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <Eigen/Dense>

namespace srsp::dynamics {

/** @brief Available control laws. Unknown reserved values must fail loudly. */
enum class ControlLaw : std::int32_t {
  kNone = 0,  ///< No control; the actuator commands stay zero.
  kPid = 1,   ///< Per-joint PID on position.
  kLqr = 2,   ///< Reserved: linear-quadratic regulator.
};

/** @brief Parses a law name; empty result for unknown names. */
[[nodiscard]] std::optional<ControlLaw> parse_control_law(std::string_view text);

/** @brief Canonical law name. */
[[nodiscard]] const char* to_string(ControlLaw law) noexcept;

/** @brief Per-joint PID gains. */
struct PidGains {
  double kp = 0.0;
  double ki = 0.0;
  double kd = 0.0;
};

/**
 * @brief Single-channel PID with clamping.
 *
 * Derivative term uses the measured velocity (no setpoint kick) and the integral
 * is clamped so a saturated actuator cannot wind up.
 */
class PidController {
 public:
  PidController() = default;
  PidController(PidGains gains, double output_limit);

  /** @brief Advances one control tick and returns the clamped command. */
  double update(double target, double position, double velocity, double dt);

  /** @brief Clears the integral term. */
  void reset() noexcept { integral_ = 0.0; }

  [[nodiscard]] bool saturated() const noexcept { return saturated_; }

 private:
  PidGains gains_{};
  double limit_ = 0.0;
  double integral_ = 0.0;
  bool saturated_ = false;
};

/** @brief One notable actuator event produced during a step. */
struct ControlEvent {
  std::string kind;      ///< "saturation" or "limit".
  std::string actuator;  ///< Actuator id.
  double requested = 0.0;
  double applied = 0.0;
};

/**
 * @brief Builds the allocation matrix B for an assembled model.
 *
 * Column i is the generalised force produced by actuator i at unit command.
 * @param dynamics Solver built from the model.
 * @param q Configuration used to evaluate the Jacobians.
 * @return Matrix of size nv x actuator_count.
 */
[[nodiscard]] Eigen::MatrixXd build_allocation_matrix(const RigidBodyDynamics& dynamics,
                                                      const Eigen::VectorXd& q);

}  // namespace srsp::dynamics

#endif  // SRSP_DYNAMICS_CONTROL_HPP
