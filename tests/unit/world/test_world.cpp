/**
 * @file test_world.cpp
 * @brief W3: multi-entity world, atomic commit and snapshot publication.
 */
#include <srsp/core/environment.hpp>
#include <srsp/core/world.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>

using srsp::core::SnapshotStore;
using srsp::core::World;
using srsp::core::WorldCommand;
using srsp::core::WorldEntity;

namespace {

WorldEntity make_entity(const char* id, double x, double vx) {
  WorldEntity entity;
  entity.id = id;
  entity.position_m = {x, 0.0, 0.0};
  entity.velocity_m_s = {vx, 0.0, 0.0};
  return entity;
}

double decode_position(const SnapshotStore::Lease& lease, std::size_t index) {
  double value = 0.0;
  const std::size_t offset = World::kSnapshotHeaderBytes + index * World::kBytesPerEntity + 64;
  std::memcpy(&value, lease.bytes().data() + offset, sizeof(double));
  return value;
}

}  // namespace

TEST_CASE("two entities share one snapshot per step", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/satellite", 0.0, 1.0), &error));
  REQUIRE(world.add_entity(make_entity("entity/probe", 10.0, -2.0), &error));
  CHECK(world.entities().size() == 2u);  // sorted: probe, satellite

  REQUIRE(world.step(0.5, &error));
  CHECK(world.step_index() == 1u);
  CHECK(world.latest_id().generation == 1u);

  const auto lease = world.acquire_latest();
  REQUIRE(lease.has_value());
  CHECK(lease->bytes().size() == World::kSnapshotHeaderBytes + 2u * World::kBytesPerEntity);
  // Sorted order: "entity/probe" first.
  CHECK(decode_position(*lease, 0u) == 9.0);
  CHECK(decode_position(*lease, 1u) == 0.5);
}

TEST_CASE("duplicate entity ids are rejected", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 0.0, 0.0), &error));
  CHECK_FALSE(world.add_entity(make_entity("entity/a", 1.0, 0.0), &error));
  CHECK(error.find("duplicate") != std::string::npos);
  CHECK(world.entities().size() == 1u);
}

TEST_CASE("commands only move their target", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 0.0, 0.0), &error));
  REQUIRE(world.add_entity(make_entity("entity/b", 0.0, 0.0), &error));

  WorldCommand command;
  command.entity = "entity/b";
  command.delta_velocity_m_s = {3.0, 0.0, 0.0};
  world.push_command(command);

  REQUIRE(world.step(1.0, &error));
  const auto* a = world.find("entity/a");
  const auto* b = world.find("entity/b");
  REQUIRE(a != nullptr);
  REQUIRE(b != nullptr);
  CHECK(a->velocity_m_s[0] == 0.0);
  CHECK(a->position_m[0] == 0.0);
  CHECK(b->velocity_m_s[0] == 3.0);
  CHECK(b->position_m[0] == 3.0);
}

TEST_CASE("a bad command leaves state and generation untouched", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 1.0, 0.0), &error));
  REQUIRE(world.step(1.0, &error));
  const auto generation = world.latest_id().generation;

  WorldCommand command;
  command.entity = "entity/ghost";
  command.delta_velocity_m_s = {1.0, 0.0, 0.0};
  world.push_command(command);

  CHECK_FALSE(world.step(1.0, &error));
  CHECK(error.find("unknown entity") != std::string::npos);
  CHECK(world.step_index() == 1u);
  CHECK(world.latest_id().generation == generation);
  CHECK(world.find("entity/a")->position_m[0] == 1.0);
}

TEST_CASE("a non-finite state blocks the commit", "[world]") {
  World world;
  std::string error;
  WorldEntity entity = make_entity("entity/a", 0.0, 0.0);
  entity.velocity_m_s[0] = std::numeric_limits<double>::infinity();
  REQUIRE(world.add_entity(entity, &error));

  CHECK_FALSE(world.step(1.0, &error));
  CHECK(error.find("non-finite") != std::string::npos);
  CHECK(world.step_index() == 0u);
  CHECK_FALSE(world.acquire_latest().has_value());
}

TEST_CASE("an invalid step length is rejected", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 0.0, 1.0), &error));
  CHECK_FALSE(world.step(-1.0, &error));
  CHECK(world.step_index() == 0u);
  CHECK_FALSE(world.step(std::numeric_limits<double>::quiet_NaN(), &error));
}

TEST_CASE("old generations are evicted but the newest stays readable", "[world]") {
  World world(2);
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 0.0, 1.0), &error));
  REQUIRE(world.step(1.0, &error));
  const auto first = world.latest_id();
  REQUIRE(world.step(1.0, &error));
  REQUIRE(world.step(1.0, &error));
  REQUIRE(world.step(1.0, &error));

  const auto newest = world.acquire_latest();
  REQUIRE(newest.has_value());
  // The first generation has been evicted (retained = 2).
  CHECK_FALSE(world.acquire(first).has_value());
  CHECK(world.acquire_latest()->bytes().size() ==
        World::kSnapshotHeaderBytes + World::kBytesPerEntity);
  CHECK(world.latest_id().generation > first.generation);
}
TEST_CASE("an environment turns the world into an orbit integrator", "[world]") {
  World world;
  std::string error;
  constexpr double mu = 3.986004418e14;
  constexpr double radius = 7.0e6;
  WorldEntity orbiter;
  orbiter.id = "entity/orbiter";
  orbiter.position_m = {radius, 0.0, 0.0};
  orbiter.velocity_m_s = {0.0, srsp::core::circular_speed(mu, radius), 0.0};
  REQUIRE(world.add_entity(orbiter, &error));

  srsp::core::EnvironmentSpec spec;
  spec.earth.id = "earth";
  spec.earth.mu = mu;
  spec.earth.radius_m = 6.371e6;
  world.set_environment(spec);
  REQUIRE(world.has_environment());

  const double period = srsp::core::orbital_period(mu, radius);
  const int steps = 2000;
  const double dt = period / static_cast<double>(steps);
  for (int i = 0; i < steps; ++i) {
    REQUIRE(world.step(dt, &error));
  }
  const auto* after = world.find("entity/orbiter");
  REQUIRE(after != nullptr);
  const double drift =
      srsp::core::norm({after->position_m[0] - radius, after->position_m[1], after->position_m[2]});
  std::printf("world orbit drift=%.3e m\n", drift);
  CHECK(drift / radius < 1e-6);
  CHECK(world.latest_id().generation == static_cast<std::uint64_t>(steps));
}
TEST_CASE("thrust accelerates and burns propellant", "[world]") {
  World world;
  std::string error;
  WorldEntity tug;
  tug.id = "entity/tug";
  tug.mass_kg = 1000.0;
  tug.propellant_kg = 100.0;
  tug.isp_s = 300.0;
  tug.thrust_n = 100.0;
  REQUIRE(world.add_entity(tug, &error));

  const double dt = 0.01;
  const int steps = 100;
  for (int i = 0; i < steps; ++i) {
    REQUIRE(world.step(dt, &error));
  }
  const auto* after = world.find("entity/tug");
  REQUIRE(after != nullptr);
  const double m_dot = 100.0 / (300.0 * 9.80665);
  const double expected_mass = 1000.0 - m_dot * (dt * steps);
  CHECK(std::abs(after->mass_kg - expected_mass) < 1e-6);
  CHECK(std::abs(after->propellant_kg - (100.0 - m_dot * dt * steps)) < 1e-6);
  // Small-dt approximation: v ~= F/m0 * t = 0.1 m/s after one second.
  CHECK(after->velocity_m_s[0] > 0.09);
  CHECK(after->position_m[0] > 0.0);
}

TEST_CASE("propellant exhaustion stops the thrust", "[world]") {
  World world;
  std::string error;
  WorldEntity tug;
  tug.id = "entity/tug";
  tug.mass_kg = 100.0;
  tug.propellant_kg = 0.005;
  tug.isp_s = 300.0;
  tug.thrust_n = 100.0;
  REQUIRE(world.add_entity(tug, &error));

  for (int i = 0; i < 100; ++i) {
    REQUIRE(world.step(0.01, &error));
  }
  const auto* after = world.find("entity/tug");
  REQUIRE(after != nullptr);
  CHECK(after->propellant_kg == 0.0);
  CHECK(after->thrust_n == 0.0);
  CHECK(std::abs(after->mass_kg - 99.995) < 1e-6);

  const double velocity = after->velocity_m_s[0];
  REQUIRE(world.step(0.01, &error));
  CHECK(world.find("entity/tug")->velocity_m_s[0] == velocity);
}

TEST_CASE("a thrust command sets the actuator", "[world]") {
  World world;
  std::string error;
  WorldEntity actuator = make_entity("entity/tug", 0.0, 0.0);
  actuator.isp_s = 300.0;
  actuator.propellant_kg = 1.0;
  REQUIRE(world.add_entity(actuator, &error));
  WorldCommand command;
  command.entity = "entity/tug";
  command.kind = srsp::core::WorldCommandKind::kSetThrust;
  command.value = 25.0;
  world.push_command(command);
  REQUIRE(world.step(0.01, &error));
  CHECK(world.find("entity/tug")->thrust_n == 25.0);
}

TEST_CASE("thrust without an impulse is rejected", "[world]") {
  World world;
  std::string error;
  WorldEntity tug = make_entity("entity/tug", 0.0, 0.0);
  tug.thrust_n = 10.0;
  tug.isp_s = 0.0;
  REQUIRE(world.add_entity(tug, &error));
  CHECK_FALSE(world.step(0.01, &error));
  CHECK(error.find("isp") != std::string::npos);
  CHECK(world.step_index() == 0u);
}
namespace {

double decode_mass(const SnapshotStore::Lease& lease, std::size_t index) {
  double value = 0.0;
  const std::size_t offset =
      World::kSnapshotHeaderBytes + index * World::kBytesPerEntity + 64 + 6 * sizeof(double);
  std::memcpy(&value, lease.bytes().data() + offset, sizeof(double));
  return value;
}

srsp::core::EnvironmentSpec sun_and_earth() {
  srsp::core::EnvironmentSpec spec;
  spec.earth.id = "earth";
  spec.earth.mu = 3.986004418e14;
  spec.earth.radius_m = 6.371e6;
  spec.sun.id = "sun";
  spec.sun.position_m = {1.495978707e11, 0.0, 0.0};
  return spec;
}

}  // namespace

TEST_CASE("solar pressure pushes the entity away from the sun", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.area_m2 = 2.0;
  craft.reflectivity = 1.5;
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());

  for (int i = 0; i < 100; ++i) {
    REQUIRE(world.step(1.0, &error));
  }
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  // The sun is at +x, so the pressure accelerates along -x.
  CHECK(after->velocity_m_s[0] < 0.0);
}

TEST_CASE("atmospheric drag removes orbital energy", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 500.0;
  craft.area_m2 = 4.0;
  craft.drag_coefficient = 2.2;
  craft.position_m = {6.771e6, 0.0, 0.0};  // 400 km altitude
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 6.771e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));

  srsp::core::EnvironmentSpec spec = sun_and_earth();
  spec.atmosphere.enabled = true;
  spec.atmosphere.rho0_kg_m3 = 4.0e-12;
  spec.atmosphere.reference_altitude_m = 400.0e3;
  spec.atmosphere.scale_height_m = 60.0e3;
  world.set_environment(spec);

  const double before = srsp::core::norm(world.find("entity/craft")->velocity_m_s);
  for (int i = 0; i < 200; ++i) {
    REQUIRE(world.step(1.0, &error));
  }
  const double after = srsp::core::norm(world.find("entity/craft")->velocity_m_s);
  CHECK(after < before);
}

TEST_CASE("the snapshot carries the entity mass", "[world]") {
  World world;
  std::string error;
  WorldEntity craft = make_entity("entity/craft", 0.0, 0.0);
  craft.mass_kg = 250.0;
  REQUIRE(world.add_entity(craft, &error));
  REQUIRE(world.step(0.1, &error));
  const auto lease = world.acquire_latest();
  REQUIRE(lease.has_value());
  CHECK(lease->bytes().size() == World::kSnapshotHeaderBytes + World::kBytesPerEntity);
  CHECK(decode_mass(*lease, 0u) == 250.0);
}

TEST_CASE("pressure-centre offsets produce a torque diagnostic", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.area_m2 = 2.0;
  craft.reflectivity = 1.5;
  craft.center_of_pressure_m = {0.0, 0.0, 1.0};
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());
  REQUIRE(world.step(1.0, &error));
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  // Force along -x crossed with a +z offset gives a torque on -y.
  CHECK(std::abs(after->last_torque_nm[1]) > 0.0);
}
TEST_CASE("gravity-gradient torque spins a tilted body", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.inertia = {10.0, 0.0, 0.0, 0.0, 20.0, 0.0, 0.0, 0.0, 30.0};
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  // Tilt about z so the principal axes are no longer aligned with r.
  craft.attitude = {0.0, 0.0, 0.3826834, 0.9238795};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());

  for (int i = 0; i < 100; ++i) {
    REQUIRE(world.step(0.1, &error));
  }
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  CHECK(srsp::core::norm(after->omega_body_rad_s) > 1e-9);

  double quat_norm = 0.0;
  for (double value : after->attitude) {
    quat_norm += value * value;
  }
  CHECK(std::abs(std::sqrt(quat_norm) - 1.0) < 1e-12);
}

TEST_CASE("a saturated wheel stops absorbing momentum", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.inertia = {10.0, 0.0, 0.0, 0.0, 10.0, 0.0, 0.0, 0.0, 10.0};
  craft.wheel_max_momentum_nms = 0.05;
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());

  WorldCommand command;
  command.entity = "entity/craft";
  command.kind = srsp::core::WorldCommandKind::kSetWheelTorque;
  command.value = 1.0;  // N*m, far above what the wheel can store
  world.push_command(command);

  for (int i = 0; i < 5; ++i) {
    REQUIRE(world.step(0.1, &error));
  }
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  CHECK(std::abs(after->wheel_momentum_nms - 0.05) < 1e-12);
  // The reaction torque turns the body the other way.
  CHECK(after->omega_body_rad_s[0] < 0.0);
}
TEST_CASE("mass properties follow the propellant", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.dry_mass_kg = 90.0;
  craft.dry_com_m = {0.1, 0.0, 0.0};
  craft.dry_inertia = {10.0, 0.0, 0.0, 0.0, 20.0, 0.0, 0.0, 0.0, 30.0};
  craft.propellant_kg = 10.0;
  craft.tank_com_m = {0.0, 0.0, 1.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());
  REQUIRE(world.step(1.0, &error));

  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  CHECK(after->mass_kg == 100.0);
  CHECK(std::abs(after->center_of_mass_m[0] - 0.09) < 1e-12);
  CHECK(std::abs(after->center_of_mass_m[1]) < 1e-12);
  CHECK(std::abs(after->center_of_mass_m[2] - 0.1) < 1e-12);
  // Parallel-axis terms move the tensor away from the dry one.
  CHECK(after->inertia[0] > 10.0);
  CHECK(after->inertia[8] > 30.0);
}

TEST_CASE("the snapshot carries the attitude", "[world]") {
  World world;
  std::string error;
  WorldEntity craft = make_entity("entity/craft", 7.0e6, 0.0);
  craft.attitude = {0.0, 0.0, 0.3826834, 0.9238795};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());
  REQUIRE(world.step(0.1, &error));

  const auto lease = world.acquire_latest();
  REQUIRE(lease.has_value());
  const std::size_t base = World::kSnapshotHeaderBytes + 64 + 7 * sizeof(double);
  double quaternion[4] = {0.0, 0.0, 0.0, 0.0};
  std::memcpy(quaternion, lease->bytes().data() + base, sizeof(quaternion));
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  CHECK(std::abs(quaternion[3] - after->attitude[3]) < 1e-12);
  CHECK(std::abs(quaternion[2] - after->attitude[2]) < 1e-12);
}
TEST_CASE("the snapshot header records version, stride and count", "[world]") {
  World world;
  std::string error;
  REQUIRE(world.add_entity(make_entity("entity/a", 0.0, 0.0), &error));
  REQUIRE(world.add_entity(make_entity("entity/b", 0.0, 0.0), &error));
  REQUIRE(world.step(0.1, &error));
  const auto lease = world.acquire_latest();
  REQUIRE(lease.has_value());
  const auto header = World::decode_header(lease->bytes());
  CHECK(header.version == World::kSnapshotVersion);
  CHECK(header.stride == World::kBytesPerEntity);
  CHECK(header.count == 2u);
}

TEST_CASE("thrusters desaturate a full wheel", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.propellant_kg = 1.0;
  craft.isp_s = 300.0;
  craft.inertia = {10.0, 0.0, 0.0, 0.0, 10.0, 0.0, 0.0, 0.0, 10.0};
  craft.wheel_max_momentum_nms = 0.05;
  craft.wheel_momentum_nms = 0.05;  // already full
  craft.desaturation_torque_nm = 0.01;
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());

  REQUIRE(world.step(0.1, &error));
  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  CHECK(after->wheel_momentum_nms < 0.05);
  CHECK(after->propellant_kg < 1.0);
}

TEST_CASE("the pressure centre moves with the angle of attack", "[world]") {
  World world;
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.area_m2 = 2.0;
  craft.drag_coefficient = 2.2;
  craft.aero_cp_arm_m = 0.5;
  craft.position_m = {6.771e6, 0.0, 0.0};
  // Velocity with a vertical component: the flow hits at an angle.
  craft.velocity_m_s = {0.0, 7500.0, 500.0};
  REQUIRE(world.add_entity(craft, &error));

  srsp::core::EnvironmentSpec spec = sun_and_earth();
  spec.atmosphere.enabled = true;
  spec.atmosphere.rho0_kg_m3 = 4.0e-12;
  spec.atmosphere.reference_altitude_m = 400.0e3;
  spec.atmosphere.scale_height_m = 60.0e3;
  world.set_environment(spec);
  REQUIRE(world.step(0.1, &error));

  const auto* after = world.find("entity/craft");
  REQUIRE(after != nullptr);
  // An angle of attack produces a pitching torque about body Y.
  CHECK(std::abs(after->last_torque_nm[1]) > 0.0);
}
TEST_CASE("a celestial manifest becomes an environment instance", "[world][celestial]") {
  const char* components = std::getenv("SRSP_TEST_COMPONENTS");
  if (components == nullptr) {
    SKIP("SRSP_TEST_COMPONENTS is not set");
  }
  std::ifstream file(std::string(components) + "/earth.component.json");
  REQUIRE(file.good());
  std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

  World world;
  std::string error;
  REQUIRE(world.add_celestial(json, &error));
  CHECK(world.has_environment());
  const auto* earth = world.celestial(1);
  REQUIRE(earth != nullptr);
  CHECK(earth->id == "earth");
  CHECK(earth->mu == 3.986004418e14);
  CHECK(world.celestial(0) == nullptr);

  // The registered instance drives gravity: a stationary entity starts falling.
  WorldEntity entity;
  entity.id = "entity/test";
  entity.position_m = {6371000.0 + 400000.0, 0.0, 0.0};
  REQUIRE(world.add_entity(entity, &error));
  REQUIRE(world.step(1.0, &error));
  const auto* after = world.find("entity/test");
  REQUIRE(after != nullptr);
  CHECK(after->velocity_m_s[0] < 0.0);
}

TEST_CASE("invalid and unknown celestial manifests are rejected", "[world][celestial]") {
  World world;
  std::string error;
  CHECK_FALSE(world.add_celestial("{}", &error));
  CHECK_FALSE(error.empty());
  CHECK_FALSE(world.has_environment());

  const std::string jupiter = R"({
    "schema": "srsp.component/1", "kind": "env.celestial",
    "id": "org.srsp.env.jupiter", "version": "1.0.0",
    "params": {"type": "object", "properties": {
      "mu": {"type": "number", "default": 1.26686534e17},
      "radius_m": {"type": "number", "default": 69911000.0}}}})";
  CHECK_FALSE(world.add_celestial(jupiter, &error));
  CHECK(error.find("unsupported") != std::string::npos);
  CHECK(world.celestial(1) == nullptr);
}

TEST_CASE("setting an environment registers all three slots", "[world][celestial]") {
  World world;
  world.set_environment(srsp::core::EnvironmentSpec{});
  CHECK(world.celestial(0) != nullptr);
  CHECK(world.celestial(1) != nullptr);
  CHECK(world.celestial(2) != nullptr);
  CHECK(world.celestial(3) == nullptr);
}
TEST_CASE("reset clears entities and restarts the step counter", "[world]") {
  World world;
  WorldEntity entity;
  entity.id = "entity/a";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  REQUIRE(world.step(0.01, &error));
  REQUIRE(world.step_index() == 1u);
  CHECK(world.find("entity/a") != nullptr);

  world.reset();
  CHECK(world.step_index() == 0u);
  CHECK(world.find("entity/a") == nullptr);
  // The snapshot store keeps its history; the step counter restarts.\n
  // CHECK(world.latest_id().generation == 1u);

  // The same id can be added again and stepped from zero.
  REQUIRE(world.add_entity(entity, &error));
  CHECK(world.find("entity/a") != nullptr);
  REQUIRE(world.step(0.01, &error));
  CHECK(world.step_index() == 1u);
}
TEST_CASE("joint torque commands reach the entity", "[world][command]") {
  World world;
  WorldEntity entity;
  entity.id = "entity/a";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  CHECK(world.joint_torque("entity/a", 2) == 0.0);

  WorldCommand command;
  command.entity = "entity/a";
  command.kind = srsp::core::WorldCommandKind::kJointTorque;
  command.joint = 2;
  command.value = 1.5;
  world.push_command(command);
  REQUIRE(world.step(0.01, &error));
  CHECK(world.joint_torque("entity/a", 2) == 1.5);
  CHECK(world.joint_torque("entity/a", 1) == 0.0);
  CHECK(world.joint_torque("entity/b", 2) == 0.0);

  world.reset();
  CHECK(world.joint_torque("entity/a", 2) == 0.0);
}

TEST_CASE("a non-finite joint torque is rejected", "[world][command]") {
  World world;
  WorldEntity entity;
  entity.id = "entity/a";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  WorldCommand command;
  command.entity = "entity/a";
  command.kind = srsp::core::WorldCommandKind::kJointTorque;
  command.joint = 0;
  command.value = std::numeric_limits<double>::quiet_NaN();
  world.push_command(command);
  CHECK_FALSE(world.step(0.01, &error));
  CHECK(error.find("joint torque") != std::string::npos);
  CHECK(world.step_index() == 0u);
}
TEST_CASE("health events report wheel saturation", "[world][health]") {
  World world;
  std::vector<srsp::core::WorldEvent> events;
  world.on_event = [&](const srsp::core::WorldEvent& event) { events.push_back(event); };
  std::string error;
  WorldEntity craft;
  craft.id = "entity/craft";
  craft.mass_kg = 100.0;
  craft.inertia = {10.0, 0.0, 0.0, 0.0, 10.0, 0.0, 0.0, 0.0, 10.0};
  craft.wheel_max_momentum_nms = 0.05;
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());
  WorldCommand command;
  command.entity = "entity/craft";
  command.kind = srsp::core::WorldCommandKind::kSetWheelTorque;
  command.value = 1.0;
  world.push_command(command);
  for (int i = 0; i < 5; ++i) {
    REQUIRE(world.step(0.1, &error));
  }
  bool saturated = false;
  for (const auto& event : events) {
    if (event.kind == "wheel_saturation" && event.entity == "entity/craft") {
      saturated = true;
    }
  }
  CHECK(saturated);
}

TEST_CASE("health events report propellant exhaustion", "[world][health]") {
  World world;
  std::vector<srsp::core::WorldEvent> events;
  world.on_event = [&](const srsp::core::WorldEvent& event) { events.push_back(event); };
  std::string error;
  WorldEntity tug;
  tug.id = "entity/tug";
  tug.mass_kg = 100.0;
  tug.propellant_kg = 0.005;
  tug.isp_s = 300.0;
  tug.thrust_n = 100.0;
  REQUIRE(world.add_entity(tug, &error));
  for (int i = 0; i < 100; ++i) {
    REQUIRE(world.step(0.01, &error));
  }
  bool exhausted = false;
  for (const auto& event : events) {
    if (event.kind == "propellant_exhausted" && event.entity == "entity/tug") {
      exhausted = true;
    }
  }
  CHECK(exhausted);
}
TEST_CASE("world time advances with successful steps and resets", "[world]") {
  World world;
  WorldEntity entity;
  entity.id = "entity/a";
  std::string error;
  REQUIRE(world.add_entity(entity, &error));
  REQUIRE(world.step(0.5, &error));
  CHECK(world.time_s() == 0.5);
  world.reset();
  CHECK(world.time_s() == 0.0);
}
TEST_CASE("WorldPose views round-trip the entity translation", "[world][pose]") {
  WorldEntity entity;
  entity.position_m = {1.0e7, -2.5e3, 3.25};
  entity.velocity_m_s = {-7.5, 0.125, 1.0e-9};
  entity.mass_kg = 42.0;
  entity.attitude = {0.0, 0.0, 0.7071067811865476, 0.7071067811865476};
  const srsp::core::WorldPose pose = srsp::core::to_world_pose(entity);
  CHECK(pose.position_m == entity.position_m);
  CHECK(pose.velocity_m_s == entity.velocity_m_s);
  WorldEntity target;
  target.mass_kg = 99.0;
  const auto attitude = target.attitude;
  srsp::core::apply_world_pose(pose, &target);
  CHECK(target.position_m == entity.position_m);
  CHECK(target.velocity_m_s == entity.velocity_m_s);
  CHECK(target.mass_kg == 99.0);
  CHECK(target.attitude == attitude);
  srsp::core::apply_world_pose(pose, nullptr);
}
TEST_CASE("health events are dispatched only after a committed step", "[world][health]") {
  World world;
  std::vector<srsp::core::WorldEvent> events;
  std::vector<std::string> order;
  world.on_event = [&](const srsp::core::WorldEvent& event) {
    events.push_back(event);
    order.push_back("event");
  };
  world.on_commit = [&](const srsp::core::SnapshotId&,
                        const std::vector<srsp::core::WorldEntity>&) { order.push_back("commit"); };
  WorldEntity craft;
  craft.id = "entity/a";
  craft.mass_kg = 100.0;
  craft.inertia = {10.0, 0.0, 0.0, 0.0, 10.0, 0.0, 0.0, 0.0, 10.0};
  craft.wheel_max_momentum_nms = 0.05;
  craft.position_m = {7.0e6, 0.0, 0.0};
  craft.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  std::string error;
  REQUIRE(world.add_entity(craft, &error));
  world.set_environment(sun_and_earth());
  WorldCommand command;
  command.entity = "entity/a";
  command.kind = srsp::core::WorldCommandKind::kSetWheelTorque;
  command.value = 1.0;
  world.push_command(command);
  REQUIRE(world.step(0.1, &error));
  REQUIRE(!events.empty());
  REQUIRE(!order.empty());
  CHECK(order.front() == "commit");
  bool dispatched = false;
  for (const auto& entry : order) {
    dispatched = dispatched || entry == "event";
  }
  CHECK(dispatched);

  World failing;
  std::vector<srsp::core::WorldEvent> failed_events;
  failing.on_event = [&](const srsp::core::WorldEvent& event) { failed_events.push_back(event); };
  WorldEntity first = craft;
  REQUIRE(failing.add_entity(first, &error));
  failing.set_environment(sun_and_earth());
  WorldEntity second;
  second.id = "entity/b";
  REQUIRE(failing.add_entity(second, &error));
  failing.set_mover_for("entity/b", [](srsp::core::WorldEntity*, double, const srsp::core::Vec3&,
                                       std::string* mover_error) {
    if (mover_error != nullptr) {
      *mover_error = "forced failure";
    }
    return false;
  });
  failing.push_command(command);
  std::string failure;
  CHECK_FALSE(failing.step(0.1, &failure));
  CHECK(failed_events.empty());
  CHECK(failing.step_index() == 0);
}
TEST_CASE("WorldPose view follows the point path", "[world][pose]") {
  World world;
  WorldEntity point;
  point.id = "entity/point";
  point.position_m = {7.0e6, 0.0, 0.0};
  point.velocity_m_s = {0.0, srsp::core::circular_speed(3.986004418e14, 7.0e6), 0.0};
  std::string error;
  REQUIRE(world.add_entity(point, &error));
  world.set_environment(sun_and_earth());
  double max_quat_norm = 0.0;
  for (int step = 0; step < 200; ++step) {
    REQUIRE(world.step(0.01, &error));
    const auto* entity = world.find("entity/point");
    REQUIRE(entity != nullptr);
    const srsp::core::WorldPose pose = srsp::core::to_world_pose(*entity);
    CHECK(pose.position_m == entity->position_m);
    CHECK(pose.velocity_m_s == entity->velocity_m_s);
    double norm = 0.0;
    for (double value : entity->attitude) {
      norm += value * value;
    }
    max_quat_norm = std::max(max_quat_norm, std::abs(std::sqrt(norm) - 1.0));
  }
  std::printf("kPoint WorldPose harness: max |norm(q)-1| = %.3e\n", max_quat_norm);
  CHECK(max_quat_norm < 1e-9);
}
TEST_CASE("an external ephemeris provider overrides body positions per step", "[world]") {
  constexpr double mu = 3.986004418e14;
  constexpr std::array<double, 3> sun_position{1.5e11, 0.0, 0.0};
  constexpr std::array<double, 3> moon_position{3.8e8, 0.0, 0.0};

  auto base_spec = []() {
    srsp::core::EnvironmentSpec spec;
    spec.earth.mu = 3.986004418e14;
    spec.earth.radius_m = 6.371e6;
    spec.sun.mu = 1.32712440018e20;
    spec.sun.radius_m = 6.96e8;
    spec.moon.mu = 4.9028e12;
    spec.use_third_body = true;
    return spec;
  };

  srsp::core::EnvironmentSpec reference_spec = base_spec();
  reference_spec.sun.position_m = sun_position;
  reference_spec.moon.position_m = moon_position;

  World reference;
  std::string error;
  WorldEntity entity = make_entity("entity/probe", 7.0e6, 0.0);
  entity.velocity_m_s = {0.0, 7500.0, 0.0};
  REQUIRE(reference.add_entity(entity, &error));
  reference.set_environment(reference_spec);
  for (int step = 0; step < 5; ++step) {
    REQUIRE(reference.step(10.0, &error));
  }

  World provided;
  REQUIRE(provided.add_entity(entity, &error));
  provided.set_environment(base_spec());
  std::vector<std::string> names;
  std::vector<double> times;
  provided.set_ephemeris_provider([&](const std::string& body, double time_s,
                                      World::EphemerisBodyState* state,
                                      std::string* provider_error) {
    names.push_back(body);
    times.push_back(time_s);
    if (state == nullptr) {
      if (provider_error != nullptr) {
        *provider_error = "missing state";
      }
      return false;
    }
    state->position_m =
        body == "SUN" ? sun_position : (body == "MOON" ? moon_position : std::array<double, 3>{});
    state->velocity_m_s = {0.0, 0.0, 0.0};
    return true;
  });
  CHECK(provided.has_ephemeris_provider());
  for (int step = 0; step < 5; ++step) {
    REQUIRE(provided.step(10.0, &error));
  }
  REQUIRE(names.size() == 15);
  CHECK(names[0] == "SUN");
  CHECK(names[1] == "EARTH");
  CHECK(names[2] == "MOON");
  CHECK(times[0] == 0.0);
  CHECK(times[3] == 10.0);
  CHECK(times[12] == 40.0);

  const auto* ref_after = reference.find("entity/probe");
  const auto* got_after = provided.find("entity/probe");
  REQUIRE(ref_after != nullptr);
  REQUIRE(got_after != nullptr);
  for (std::size_t axis = 0; axis < 3; ++axis) {
    CHECK(std::abs(ref_after->position_m[axis] - got_after->position_m[axis]) <= 1e-9);
    CHECK(std::abs(ref_after->velocity_m_s[axis] - got_after->velocity_m_s[axis]) <= 1e-9);
  }
  provided.clear_ephemeris_provider();
  CHECK_FALSE(provided.has_ephemeris_provider());
}

TEST_CASE("a failing ephemeris provider aborts the step without a commit", "[world]") {
  World world;
  std::string error;
  WorldEntity entity = make_entity("entity/probe", 7.0e6, 0.0);
  REQUIRE(world.add_entity(entity, &error));
  srsp::core::EnvironmentSpec spec;
  spec.earth.mu = 3.986004418e14;
  world.set_environment(spec);

  int calls = 0;
  world.set_ephemeris_provider([&](const std::string& body, double,
                                   World::EphemerisBodyState* state, std::string* provider_error) {
    ++calls;
    if (body == "MOON") {
      if (provider_error != nullptr) {
        *provider_error = "no moon kernel";
      }
      return false;
    }
    state->position_m = {0.0, 0.0, 0.0};
    state->velocity_m_s = {0.0, 0.0, 0.0};
    return true;
  });
  CHECK_FALSE(world.step(0.01, &error));
  CHECK(error.find("ephemeris provider failed for MOON") != std::string::npos);
  CHECK(error.find("no moon kernel") != std::string::npos);
  CHECK(calls == 3);
  CHECK(world.latest_id().generation == 0u);
  CHECK(world.step_index() == 0u);
  CHECK(std::abs(world.find("entity/probe")->position_m[0] - 7.0e6) == 0.0);

  world.set_ephemeris_provider(
      [](const std::string&, double, World::EphemerisBodyState* state, std::string*) {
        state->position_m = {std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
        state->velocity_m_s = {0.0, 0.0, 0.0};
        return true;
      });
  CHECK_FALSE(world.step(0.01, &error));
  CHECK(error.find("non-finite position") != std::string::npos);
  CHECK(world.latest_id().generation == 0u);

  world.clear_ephemeris_provider();
  REQUIRE(world.step(0.01, &error));
  CHECK(world.latest_id().generation == 1u);
  CHECK(calls == 3);
}