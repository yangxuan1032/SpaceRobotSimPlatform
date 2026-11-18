/**
 * @file control.cpp
 * @brief W6.6: control law parsing, PID update and allocation matrix.
 */
#include <srsp/dynamics/control.hpp>

#include <algorithm>
#include <cmath>

#include <limits>

namespace srsp::dynamics {

std::optional<ControlLaw> parse_control_law(std::string_view text) {
  if (text == "none" || text == "off") {
    return ControlLaw::kNone;
  }
  if (text == "pid") {
    return ControlLaw::kPid;
  }
  if (text == "lqr") {
    return ControlLaw::kLqr;
  }
  return std::nullopt;
}

const char* to_string(ControlLaw law) noexcept {
  switch (law) {
    case ControlLaw::kNone:
      return "none";
    case ControlLaw::kPid:
      return "pid";
    case ControlLaw::kLqr:
      return "lqr";
  }
  return "unknown";
}

PidController::PidController(PidGains gains, double output_limit)
    : gains_(gains), limit_(output_limit) {}

double PidController::update(double target, double position, double velocity, double dt) {
  if (!(dt > 0.0)) {
    return 0.0;
  }
  const double error = target - position;
  integral_ += error * dt;
  if (std::isfinite(limit_) && limit_ > 0.0) {
    integral_ = std::clamp(integral_, -limit_, limit_);
  }
  double command = gains_.kp * error + gains_.ki * integral_ - gains_.kd * velocity;
  saturated_ = false;
  if (std::isfinite(limit_) && limit_ > 0.0 && std::abs(command) > limit_) {
    command = std::copysign(limit_, command);
    saturated_ = true;
  }
  return command;
}

Eigen::MatrixXd build_allocation_matrix(const RigidBodyDynamics& dynamics,
                                        const Eigen::VectorXd& q) {
  const int nv = dynamics.nv();
  const int count = dynamics.actuator_count();
  Eigen::MatrixXd matrix = Eigen::MatrixXd::Zero(nv, count);
  if (count == 0 || q.size() != dynamics.nq()) {
    return matrix;
  }
  Eigen::VectorXd unit = Eigen::VectorXd::Zero(count);
  for (int i = 0; i < count; ++i) {
    unit.setZero();
    unit[i] = 1.0;
    matrix.col(i) = dynamics.actuator_force(q, unit);
  }
  return matrix;
}

}  // namespace srsp::dynamics
