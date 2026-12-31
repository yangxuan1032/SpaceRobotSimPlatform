/**
 * @file assembly_dynamics.hpp
 * @brief W6.5: adapts a compiled assembly to a World entity mover.
 *
 * The World owns entities and commits snapshots; the equations of motion stay
 * in RigidBodyDynamics. This adapter holds q/v for one assembly, steps it with a
 * uniform gravity vector and writes the floating base back into the entity.
 */
#ifndef SRSP_DYNAMICS_ASSEMBLY_DYNAMICS_HPP
#define SRSP_DYNAMICS_ASSEMBLY_DYNAMICS_HPP

#include <srsp/core/world.hpp>
#include <srsp/dynamics/control.hpp>
#include <srsp/dynamics/rigid_body.hpp>
#include <srsp/model/srm.hpp>

#include <array>
#include <string>
#include <vector>

namespace srsp::dynamics {

/**
 * @brief Local floating-base state of one assembly (W4-P1 value type).
 *
 * The base translation offset is relative to the owning WorldPose reference
 * point; attitude is body->inertial [x,y,z,w]. Joint arrays hold all non-base
 * generalized positions/velocities. No integrator consumes this type yet.
 */
struct ArticulationState {
  std::array<double, 3> base_offset_m{};      ///< Base reference offset from WorldPose, metres.
  std::array<double, 3> base_velocity_m_s{};  ///< Relative base velocity, m/s.
  std::array<double, 4> base_attitude{0.0, 0.0, 0.0, 1.0};  ///< body -> inertial [x,y,z,w].
  std::array<double, 3> base_omega_rad_s{};                 ///< Body angular velocity, rad/s.
  std::vector<double> joint_positions;                      ///< Non-base generalized positions.
  std::vector<double> joint_velocities;                     ///< Non-base generalized velocities.
};

/** @brief One compiled assembly driven by the tree solver. */
class AssemblyDynamics {
 public:
  /** @brief Builds the solver from a merged model (assembly output). */
  explicit AssemblyDynamics(const srsp::model::Model& model);

  [[nodiscard]] int nq() const noexcept { return nq_; }
  [[nodiscard]] int nv() const noexcept { return nv_; }

  /** @brief Mutable state for initialisation and inspection. */
  [[nodiscard]] Eigen::VectorXd& q() noexcept { return q_; }
  [[nodiscard]] Eigen::VectorXd& v() noexcept { return v_; }
  [[nodiscard]] const Eigen::VectorXd& q() const noexcept { return q_; }
  [[nodiscard]] const Eigen::VectorXd& v() const noexcept { return v_; }

  /** @brief Selects the integrator (RK4 default, semi-implicit optional). */
  void set_integrator(IntegratorKind kind) { dynamics_.set_integrator(kind); }

  /**
   * @brief Advances the assembly by @p dt with uniform gravity.
   * @return False when the state becomes non-finite.
   */
  bool step(const std::array<double, 3>& gravity_m_s2, double dt, std::string* error);

  /**
   * @brief Installs a control law.
   * @param law kPid is implemented; kLqr is reserved and returns false.
   * @param gains Per-joint PID gains.
   * @param targets Target joint positions (size = joint count).
   * @return False for a reserved law.
   */
  bool set_control_law(ControlLaw law, PidGains gains, std::vector<double> targets);

  /** @brief Replaces the joint targets without touching the law. */
  void set_targets(std::vector<double> targets) { targets_ = std::move(targets); }

  /** @brief Events produced by the most recent step. */
  [[nodiscard]] const std::vector<ControlEvent>& events() const noexcept { return events_; }

  /** @brief Currently active law. */
  [[nodiscard]] ControlLaw control_law() const noexcept { return law_; }

  /**
   * @brief Enables W4-P2 local translation mode (opt-in, default off).
   *
   * Copies q_[0..3] / v_[0..3] into world_pose() and zeroes them. Each step then
   * integrates only local increments and accumulates them into world_pose();
   * attitude and joint coordinates are unchanged.
   */
  void enable_local_translation() noexcept;

  /** @brief Returns to absolute q/v translation and copies world_pose() back. */
  void disable_local_translation() noexcept;

  [[nodiscard]] bool local_translation() const noexcept { return local_translation_; }

  /** @brief Sets the inertial translation authority (also copies it into q/v when absolute). */
  void set_world_pose(const srsp::core::WorldPose& pose) noexcept;

  /** @brief Inertial translation authority while local mode is enabled. */
  [[nodiscard]] const srsp::core::WorldPose& world_pose() const noexcept { return world_pose_; }

  /** @brief Optional generalized torque added to the computed tau on each step (size nv). */
  void set_external_torque(const Eigen::VectorXd& tau) { external_torque_ = tau; }

  /** @brief Clears the optional external generalized torque. */
  void clear_external_torque() { external_torque_.resize(0); }

  /** @brief Body ids in the order used by forward_kinematics(). */
  [[nodiscard]] const std::vector<std::string>& body_ids() const noexcept {
    return dynamics_.body_ids();
  }

  /** @brief Forward kinematics for an explicitly supplied world-frame q. */
  [[nodiscard]] std::vector<Pose> forward_kinematics(const Eigen::VectorXd& q) const {
    return dynamics_.forward_kinematics(q);
  }

  /** @brief Writes the floating base pose/velocity into a world entity. */
  void write_base(srsp::core::WorldEntity* entity) const;

 private:
  srsp::model::Model model_;
  RigidBodyDynamics dynamics_;
  bool local_translation_ = true;
  srsp::core::WorldPose world_pose_;
  Eigen::VectorXd q_;
  Eigen::VectorXd v_;
  int nq_ = 0;
  int nv_ = 0;
  ControlLaw law_ = ControlLaw::kNone;
  std::vector<PidController> pids_;
  std::vector<int> actuator_joint_;  ///< Joint index per actuator, -1 for non-joint.
  std::vector<double> targets_;
  std::vector<double> limits_;
  std::vector<ControlEvent> events_;
  Eigen::VectorXd external_torque_;
};

}  // namespace srsp::dynamics

#endif  // SRSP_DYNAMICS_ASSEMBLY_DYNAMICS_HPP
