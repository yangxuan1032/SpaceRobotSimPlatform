/**
 * @file test_assembly_dynamics.cpp
 * @brief W6.5: the assembly adapter and the World mover path agree exactly.
 */
#include <srsp/core/world.hpp>
#include <srsp/dynamics/assembly_dynamics.hpp>
#include <srsp/dynamics/control.hpp>
#include <srsp/model/srm.hpp>

#include <cmath>
#include <cstring>
#include <string>

#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstdlib>

using srsp::core::World;
using srsp::core::WorldEntity;
using srsp::dynamics::AssemblyDynamics;
using srsp::dynamics::IntegratorKind;
using srsp::dynamics::RigidBodyDynamics;

namespace {

std::string models_dir() {
  const char* models = std::getenv("SRSP_TEST_MODELS");
  return models != nullptr ? models : "";
}

}  // namespace

TEST_CASE("the assembly adapter reproduces direct tree stepping", "[assembly_dynamics]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  AssemblyDynamics adapter(loaded.model);
  adapter.disable_local_translation();  // legacy absolute path equivalence
  RigidBodyDynamics direct(loaded.model);
  REQUIRE(adapter.nq() == direct.nq());
  REQUIRE(adapter.nv() == direct.nv());

  Eigen::VectorXd q = Eigen::VectorXd::Zero(direct.nq());
  q[6] = 1.0;  // identity quaternion
  Eigen::VectorXd v = Eigen::VectorXd::Zero(direct.nv());
  adapter.q() = q;
  adapter.v() = v;

  direct.set_gravity(Eigen::Vector3d(0.0, -9.81, 0.0));
  const Eigen::VectorXd zero_tau = Eigen::VectorXd::Zero(direct.nv());
  std::string error;
  for (int step = 0; step < 10; ++step) {
    REQUIRE(adapter.step({0.0, -9.81, 0.0}, 0.001, &error));
    direct.step(&q, &v, zero_tau, 0.001);
  }

  REQUIRE(adapter.q().size() == q.size());
  for (Eigen::Index i = 0; i < q.size(); ++i) {
    CHECK(adapter.q()[i] == q[i]);
  }
  for (Eigen::Index i = 0; i < v.size(); ++i) {
    CHECK(adapter.v()[i] == v[i]);
  }
}

TEST_CASE("the adapter writes the floating base into the entity", "[assembly_dynamics]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  AssemblyDynamics adapter(loaded.model);
  WorldEntity entity;
  entity.id = "entity/arm";
  adapter.write_base(&entity);
  CHECK(entity.position_m[0] == 0.0);
  CHECK(entity.attitude[3] == 1.0);

  std::string error;
  REQUIRE(adapter.step({0.0, -9.81, 0.0}, 0.01, &error));
  adapter.write_base(&entity);
  CHECK(entity.velocity_m_s[1] < 0.0);
}

TEST_CASE("a world entity steps through the tree mover", "[assembly_dynamics]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  AssemblyDynamics adapter(loaded.model);
  World world;
  WorldEntity entity;
  entity.id = "entity/arm";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));

  world.set_mover_for("entity/arm",
                      [&adapter](WorldEntity* current, double dt, const srsp::core::Vec3& gravity,
                                 std::string* mover_error) {
                        adapter.set_world_pose(srsp::core::to_world_pose(*current));
                        if (!adapter.step(gravity, dt, mover_error)) {
                          return false;
                        }
                        adapter.write_base(current);
                        return true;
                      });

  for (int step = 0; step < 5; ++step) {
    REQUIRE(world.step(0.001, &error));
  }
  const auto* after = world.find("entity/arm");
  REQUIRE(after != nullptr);
  CHECK(after->position_m[0] == adapter.world_pose().position_m[0]);
  CHECK(after->attitude[3] == adapter.q()[6]);
  CHECK(world.latest_id().generation == 5u);
}

TEST_CASE("a failing mover aborts the step without a commit", "[assembly_dynamics]") {
  World world;
  WorldEntity entity;
  entity.id = "entity/arm";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  world.set_mover_for("entity/arm",
                      [](WorldEntity*, double, const srsp::core::Vec3&, std::string* mover_error) {
                        if (mover_error != nullptr) {
                          *mover_error = "boom";
                        }
                        return false;
                      });

  CHECK_FALSE(world.step(0.001, &error));
  CHECK(error.find("boom") != std::string::npos);
  CHECK(world.latest_id().generation == 0u);
  CHECK(world.step_index() == 0u);
}
TEST_CASE("the allocation matrix reproduces actuator_force", "[control]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  RigidBodyDynamics dynamics(loaded.model);
  Eigen::VectorXd q = Eigen::VectorXd::Zero(dynamics.nq());
  q[6] = 1.0;
  const Eigen::MatrixXd matrix = srsp::dynamics::build_allocation_matrix(dynamics, q);
  REQUIRE(matrix.rows() == dynamics.nv());
  REQUIRE(matrix.cols() == dynamics.actuator_count());

  Eigen::VectorXd commands = Eigen::VectorXd::Zero(dynamics.actuator_count());
  for (int i = 0; i < commands.size(); ++i) {
    commands[i] = 0.1 * static_cast<double>(i + 1);
  }
  const Eigen::VectorXd direct = dynamics.actuator_force(q, commands);
  const Eigen::VectorXd applied = matrix * commands;
  REQUIRE(applied.size() == direct.size());
  for (Eigen::Index i = 0; i < direct.size(); ++i) {
    CHECK(std::abs(applied[i] - direct[i]) < 1e-12);
  }
}

TEST_CASE("a pid law drives a joint to its target", "[control]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  AssemblyDynamics adapter(loaded.model);
  std::vector<double> targets(loaded.model.joints.size(), 0.0);
  targets[0] = 0.2;
  REQUIRE(adapter.set_control_law(srsp::dynamics::ControlLaw::kPid, {80.0, 2.0, 5.0}, targets));

  std::string error;
  for (int step = 0; step < 2000; ++step) {
    REQUIRE(adapter.step({0.0, 0.0, 0.0}, 0.001, &error));
  }
  const double reached = adapter.q()[7];
  CHECK(std::abs(reached - 0.2) < 0.002);
}

TEST_CASE("no control law leaves the assembly untouched", "[control]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());

  AssemblyDynamics adapter(loaded.model);
  std::vector<double> targets(loaded.model.joints.size(), 0.3);
  REQUIRE(adapter.set_control_law(srsp::dynamics::ControlLaw::kNone, {80.0, 2.0, 5.0}, targets));
  const Eigen::VectorXd before = adapter.q();
  std::string error;
  for (int step = 0; step < 10; ++step) {
    REQUIRE(adapter.step({0.0, 0.0, 0.0}, 0.001, &error));
  }
  for (Eigen::Index i = 0; i < before.size(); ++i) {
    CHECK(adapter.q()[i] == before[i]);
  }
}

TEST_CASE("the reserved lqr law fails loudly", "[control]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());
  AssemblyDynamics adapter(loaded.model);
  CHECK_FALSE(adapter.set_control_law(srsp::dynamics::ControlLaw::kLqr, {1.0, 0.0, 0.0}, {}));
  CHECK(srsp::dynamics::parse_control_law("pid") == srsp::dynamics::ControlLaw::kPid);
  CHECK_FALSE(srsp::dynamics::parse_control_law("magic").has_value());
}

TEST_CASE("a pid saturates at its limit", "[control]") {
  srsp::dynamics::PidController pid({100.0, 0.0, 0.0}, 0.5);
  const double command = pid.update(10.0, 0.0, 0.0, 0.001);
  CHECK(std::abs(command) == 0.5);
  CHECK(pid.saturated());
  pid.reset();
  const double rest = pid.update(0.0, 0.0, 0.0, 0.001);
  CHECK(rest == 0.0);
}
TEST_CASE("ArticulationState defaults describe an identity local base", "[control]") {
  const srsp::dynamics::ArticulationState state;
  CHECK(state.base_offset_m[0] == 0.0);
  CHECK(state.base_offset_m[1] == 0.0);
  CHECK(state.base_offset_m[2] == 0.0);
  CHECK(state.base_velocity_m_s[0] == 0.0);
  CHECK(state.base_velocity_m_s[1] == 0.0);
  CHECK(state.base_velocity_m_s[2] == 0.0);
  CHECK(state.base_omega_rad_s[0] == 0.0);
  CHECK(state.base_omega_rad_s[1] == 0.0);
  CHECK(state.base_omega_rad_s[2] == 0.0);
  CHECK(state.base_attitude[0] == 0.0);
  CHECK(state.base_attitude[1] == 0.0);
  CHECK(state.base_attitude[2] == 0.0);
  CHECK(state.base_attitude[3] == 1.0);
  CHECK(state.joint_positions.empty());
  CHECK(state.joint_velocities.empty());
}
TEST_CASE("local translation mode matches absolute stepping", "[assembly_dynamics]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());
  const std::array<double, 3> gravity{0.0, -9.81, 0.0};
  for (const auto kind : {IntegratorKind::kRk4, IntegratorKind::kSemiImplicit}) {
    AssemblyDynamics absolute(loaded.model);
    AssemblyDynamics local(loaded.model);
    absolute.set_integrator(kind);
    local.set_integrator(kind);
    Eigen::VectorXd q = Eigen::VectorXd::Zero(absolute.nq());
    Eigen::VectorXd v = Eigen::VectorXd::Zero(absolute.nv());
    q[0] = 7.0e6;
    q[1] = -1.5e3;
    q[6] = 1.0;
    if (q.size() > 8) {
      q[7] = 0.3;
      q[8] = -0.2;
    }
    v[1] = 123.4;
    v[3] = 0.05;
    if (v.size() > 7) {
      v[6] = 0.4;
      v[7] = -0.1;
    }
    absolute.disable_local_translation();
    absolute.q() = q;
    absolute.v() = v;
    local.q() = q;
    local.v() = v;
    srsp::core::WorldPose initial_pose;
    initial_pose.position_m = {q[0], q[1], q[2]};
    initial_pose.velocity_m_s = {v[0], v[1], v[2]};
    local.set_world_pose(initial_pose);
    for (int axis = 0; axis < 3; ++axis) {
      local.q()[axis] = 0.0;
      local.v()[axis] = 0.0;
    }
    REQUIRE(local.local_translation());
    CHECK(local.q()[0] == 0.0);
    CHECK(local.q()[1] == 0.0);
    CHECK(local.q()[2] == 0.0);
    CHECK(local.v()[0] == 0.0);
    CHECK(local.v()[1] == 0.0);
    CHECK(local.v()[2] == 0.0);
    CHECK(local.world_pose().position_m[0] == 7.0e6);
    CHECK(local.world_pose().velocity_m_s[1] == 123.4);

    double max_rel_pos = 0.0;
    double max_rel_vel = 0.0;
    double max_abs_pos = 0.0;
    double max_attitude = 0.0;
    double max_joint_q = 0.0;
    double max_joint_v = 0.0;
    double max_quat_norm = 0.0;
    std::string error;
    for (int step = 0; step < 200; ++step) {
      REQUIRE(absolute.step(gravity, 0.01, &error));
      REQUIRE(local.step(gravity, 0.01, &error));
      for (int axis = 0; axis < 3; ++axis) {
        const auto index = static_cast<std::size_t>(axis);
        const double pos_diff = local.world_pose().position_m[index] - absolute.q()[index];
        const double vel_diff = local.world_pose().velocity_m_s[index] - absolute.v()[index];
        max_abs_pos = std::max(max_abs_pos, std::abs(pos_diff));
        max_rel_pos = std::max(max_rel_pos,
                               std::abs(pos_diff) / std::max(1.0, std::abs(absolute.q()[index])));
        max_rel_vel = std::max(max_rel_vel,
                               std::abs(vel_diff) / std::max(1.0, std::abs(absolute.v()[index])));
      }
      for (Eigen::Index i = 3; i < 7; ++i) {
        max_attitude = std::max(max_attitude, std::abs(local.q()[i] - absolute.q()[i]));
      }
      for (Eigen::Index i = 7; i < absolute.nq(); ++i) {
        max_joint_q = std::max(max_joint_q, std::abs(local.q()[i] - absolute.q()[i]));
      }
      for (Eigen::Index i = 3; i < absolute.nv(); ++i) {
        max_joint_v = std::max(max_joint_v, std::abs(local.v()[i] - absolute.v()[i]));
      }
      for (Eigen::Index i = 3; i < 7; ++i) {
        max_quat_norm = std::max(max_quat_norm, std::abs(local.q().segment<4>(3).norm() - 1.0));
        max_quat_norm = std::max(max_quat_norm, std::abs(absolute.q().segment<4>(3).norm() - 1.0));
      }
    }
    std::printf(
        "local-translation harness (%s): rel_pos=%.3e rel_vel=%.3e abs_pos=%.3e attitude=%.3e "
        "joint_q=%.3e joint_v=%.3e quat_norm=%.3e\n",
        kind == IntegratorKind::kRk4 ? "rk4" : "semi_implicit", max_rel_pos, max_rel_vel,
        max_abs_pos, max_attitude, max_joint_q, max_joint_v, max_quat_norm);
    CHECK(max_rel_pos <= 1e-12);
    CHECK(max_rel_vel <= 1e-12);
    CHECK(max_attitude <= 1e-9);
    CHECK(max_joint_q <= 1e-9);
    CHECK(max_joint_v <= 1e-9);
    CHECK(max_quat_norm <= 1e-12);

    local.disable_local_translation();
    CHECK_FALSE(local.local_translation());
    CHECK(std::abs(local.q()[0] - absolute.q()[0]) / std::max(1.0, std::abs(absolute.q()[0])) <=
          1e-12);
    CHECK(std::abs(local.v()[1] - absolute.v()[1]) / std::max(1.0, std::abs(absolute.v()[1])) <=
          1e-12);
    srsp::core::WorldEntity entity;
    local.write_base(&entity);
    CHECK(entity.position_m[0] == local.world_pose().position_m[0]);
    CHECK(entity.velocity_m_s[1] == local.world_pose().velocity_m_s[1]);
  }
}
TEST_CASE("World mover syncs the entity WorldPose into local translation mode",
          "[assembly_dynamics]") {
  const std::string dir = models_dir();
  if (dir.empty()) {
    SKIP("SRSP_TEST_MODELS is not set");
  }
  const auto loaded = srsp::model::load_from_file(dir + "/arm6.srm.json");
  REQUIRE(loaded.ok());
  AssemblyDynamics adapter(loaded.model);
  REQUIRE(adapter.local_translation());
  World world;
  WorldEntity entity;
  entity.id = "entity/arm";
  entity.position_m = {1.0e7, 0.0, 0.0};
  entity.velocity_m_s = {0.0, 2.0, 0.0};
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  world.set_mover_for("entity/arm",
                      [&adapter](WorldEntity* current, double dt, const srsp::core::Vec3& gravity,
                                 std::string* mover_error) {
                        adapter.set_world_pose(srsp::core::to_world_pose(*current));
                        if (!adapter.step(gravity, dt, mover_error)) {
                          return false;
                        }
                        adapter.write_base(current);
                        return true;
                      });
  REQUIRE(world.step(0.01, &error));
  const auto* after = world.find("entity/arm");
  REQUIRE(after != nullptr);
  CHECK(adapter.q()[0] == 0.0);
  CHECK(adapter.q()[1] == 0.0);
  CHECK(after->position_m[0] == adapter.world_pose().position_m[0]);
  CHECK(after->position_m[1] == adapter.world_pose().position_m[1]);
  CHECK(after->velocity_m_s[1] == adapter.world_pose().velocity_m_s[1]);
  CHECK(after->position_m[0] > 9.9e6);
  CHECK(after->position_m[1] > 0.0);
  CHECK(after->velocity_m_s[1] == 2.0);
}