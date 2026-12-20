/**
 * @file assembly_dynamics.cpp
 * @brief W6.5: assembly adapter implementation.
 */
#include <srsp/dynamics/assembly_dynamics.hpp>

#include <cmath>

namespace srsp::dynamics {

AssemblyDynamics::AssemblyDynamics(const srsp::model::Model& model)
    : model_(model), dynamics_(model), nq_(dynamics_.nq()), nv_(dynamics_.nv()) {
  q_ = Eigen::VectorXd::Zero(nq_);
  v_ = Eigen::VectorXd::Zero(nv_);
  if (nq_ >= 7) {
    q_[6] = 1.0;  // identity quaternion (x, y, z, w)
  }

  limits_.resize(model_.actuators.size());
  actuator_joint_.assign(model_.actuators.size(), -1);
  for (std::size_t a = 0; a < model_.actuators.size(); ++a) {
    const auto& actuator = model_.actuators[a];
    int joint = -1;
    for (std::size_t j = 0; j < model_.joints.size(); ++j) {
      if (model_.joints[j].id == actuator.joint) {
        joint = static_cast<int>(j);
      }
    }
    actuator_joint_[a] = joint;
    limits_[a] =
        actuator.max_effort > 0.0 ? actuator.max_effort : std::numeric_limits<double>::infinity();
  }
  targets_.assign(model_.joints.size(), 0.0);
}

bool AssemblyDynamics::set_control_law(ControlLaw law, PidGains gains,
                                       std::vector<double> targets) {
  if (law == ControlLaw::kLqr) {
    return false;
  }
  law_ = law;
  targets_ = std::move(targets);
  pids_.clear();
  pids_.reserve(limits_.size());
  for (double limit : limits_) {
    pids_.emplace_back(gains, limit);
  }
  return true;
}
bool AssemblyDynamics::step(const std::array<double, 3>& gravity_m_s2, double dt,
                            std::string* error) {
  if (!(dt > 0.0)) {
    if (error != nullptr) {
      *error = "step length must be positive";
    }
    return false;
  }
  dynamics_.set_gravity(Eigen::Vector3d(gravity_m_s2[0], gravity_m_s2[1], gravity_m_s2[2]));
  events_.clear();
  Eigen::VectorXd tau = Eigen::VectorXd::Zero(nv_);
  if (law_ == ControlLaw::kPid && !pids_.empty()) {
    Eigen::VectorXd commands = Eigen::VectorXd::Zero(static_cast<Eigen::Index>(pids_.size()));
    for (std::size_t a = 0; a < pids_.size(); ++a) {
      const int joint = actuator_joint_[a];
      if (joint < 0 || 7 + joint >= q_.size() || 6 + joint >= v_.size()) {
        continue;
      }
      const double target =
          static_cast<std::size_t>(joint) < targets_.size() ? targets_[joint] : 0.0;
      const double command = pids_[a].update(target, q_[7 + joint], v_[6 + joint], dt);
      if (pids_[a].saturated()) {
        events_.push_back(ControlEvent{"saturation", model_.actuators[a].id, command, command});
      }
      commands[static_cast<Eigen::Index>(a)] = command;
    }
    tau = build_allocation_matrix(dynamics_, q_) * commands;
  }
  dynamics_.step(&q_, &v_, tau, dt);
  for (Eigen::Index i = 0; i < q_.size(); ++i) {
    if (!std::isfinite(q_[i])) {
      if (error != nullptr) {
        *error = "non-finite generalised position";
      }
      return false;
    }
  }
  for (Eigen::Index i = 0; i < v_.size(); ++i) {
    if (!std::isfinite(v_[i])) {
      if (error != nullptr) {
        *error = "non-finite generalised velocity";
      }
      return false;
    }
  }
  return true;
}

void AssemblyDynamics::write_base(srsp::core::WorldEntity* entity) const {
  if (entity == nullptr || q_.size() < 7 || v_.size() < 6) {
    return;
  }
  for (int axis = 0; axis < 3; ++axis) {
    entity->position_m[static_cast<std::size_t>(axis)] = q_[axis];
    entity->velocity_m_s[static_cast<std::size_t>(axis)] = v_[axis];
  }
  for (int axis = 0; axis < 4; ++axis) {
    entity->attitude[static_cast<std::size_t>(axis)] = q_[3 + axis];
  }
  entity->omega_body_rad_s = {v_[3], v_[4], v_[5]};
}

}  // namespace srsp::dynamics
