/**
 * @file studio_window.cpp
 * @brief Four-panel studio shell wired to the dynamics and renderer.
 */
#include "studio_window.hpp"

#include <array>
#include <cmath>

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSplitter>
#include <QStatusBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

namespace srsp::studio {
namespace {

/// Camera used by the RHI viewport (the Qt painter keeps its own framing).
srsp::render::CameraView studio_camera() {
  srsp::render::CameraView camera{};
  camera.eye[1] = -5.0;
  camera.up[2] = 1.0;
  camera.fov_deg = 45.0;
  camera.near_m = 0.01;
  camera.far_m = 1.0e9;
  return camera;
}

/// Converts a rotation matrix to a (x, y, z, w) quaternion.
std::array<double, 4> quaternion_from_matrix(const Eigen::Matrix3d& r) {
  std::array<double, 4> q{0.0, 0.0, 0.0, 1.0};
  const double trace = r(0, 0) + r(1, 1) + r(2, 2);
  if (trace > 0.0) {
    const double s = std::sqrt(trace + 1.0) * 2.0;
    q[3] = 0.25 * s;
    q[0] = (r(2, 1) - r(1, 2)) / s;
    q[1] = (r(0, 2) - r(2, 0)) / s;
    q[2] = (r(1, 0) - r(0, 1)) / s;
  } else if (r(0, 0) > r(1, 1) && r(0, 0) > r(2, 2)) {
    const double s = std::sqrt(1.0 + r(0, 0) - r(1, 1) - r(2, 2)) * 2.0;
    q[3] = (r(2, 1) - r(1, 2)) / s;
    q[0] = 0.25 * s;
    q[1] = (r(0, 1) + r(1, 0)) / s;
    q[2] = (r(0, 2) + r(2, 0)) / s;
  } else if (r(1, 1) > r(2, 2)) {
    const double s = std::sqrt(1.0 + r(1, 1) - r(0, 0) - r(2, 2)) * 2.0;
    q[3] = (r(0, 2) - r(2, 0)) / s;
    q[0] = (r(0, 1) + r(1, 0)) / s;
    q[1] = 0.25 * s;
    q[2] = (r(1, 2) + r(2, 1)) / s;
  } else {
    const double s = std::sqrt(1.0 + r(2, 2) - r(0, 0) - r(1, 1)) * 2.0;
    q[3] = (r(1, 0) - r(0, 1)) / s;
    q[0] = (r(0, 2) + r(2, 0)) / s;
    q[1] = (r(1, 2) + r(2, 1)) / s;
    q[2] = 0.25 * s;
  }
  return q;
}

constexpr double kStepSeconds = 1e-3;

/// Widget that paints the current scene; it asks the window for the renderer.
class Viewport final : public QWidget {
 public:
  explicit Viewport(QtRenderer* renderer, QWidget* parent = nullptr)
      : QWidget(parent), renderer_(renderer) {
    setMinimumSize(480, 320);
  }

  void set_scene(const srsp::render::Scene& scene) {
    scene_ = scene;
    update();
  }

  /// Hands the last RHI readback to the widget; an empty image falls back to
  /// the QPainter path, so the text overlay works for both backends.
  void set_rhi_image(const QImage& image) {
    rhi_image_ = image;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    if (!rhi_image_.isNull()) {
      // Hybrid path: the GPU frame is blitted as an image and the 2D overlay is
      // drawn by QPainter, which keeps text rendering off the RHI pipeline.
      painter.drawImage(rect(), rhi_image_);
    } else {
      renderer_->paint(painter, srsp::render::Viewport{width(), height()});
    }
    painter.setPen(QColor(220, 220, 220));
    painter.drawText(
        12, 20, QStringLiteral("scene bodies: %1").arg(static_cast<int>(scene_.bodies.size())));
    painter.drawText(12, 38,
                     QStringLiteral("backend: %1").arg(rhi_image_.isNull() ? "qt" : "rhi+overlay"));
  }

 private:
  QtRenderer* renderer_ = nullptr;
  srsp::render::Scene scene_{};
  QImage rhi_image_{};
};

}  // namespace

StudioWindow::StudioWindow(QtRenderer* renderer, const srsp::model::Model& model, QWidget* parent)
    : QMainWindow(parent), renderer_(renderer) {
  model_ = std::make_unique<srsp::model::Model>(model);
  assembly_ = std::make_unique<srsp::dynamics::AssemblyDynamics>(*model_);
  q_ = assembly_->q();
  v_ = assembly_->v();
  tau_ = Eigen::VectorXd::Zero(assembly_->nv());

  configure_environment();
  initialize_world();
  setWindowTitle(QStringLiteral("SRSP Studio"));
  build_panels();
  update_scene();
  refresh_properties();
}

StudioWindow::~StudioWindow() = default;

void StudioWindow::build_panels() {
  auto* viewport = new Viewport(renderer_);
  viewport_ = viewport;

  tree_ = new QTreeWidget();
  tree_->setHeaderLabels({QStringLiteral("Object"), QStringLiteral("Type")});
  auto* bodies = new QTreeWidgetItem(tree_, {QStringLiteral("bodies")});
  bodies->setExpanded(true);
  for (const auto& body : model_->bodies) {
    new QTreeWidgetItem(bodies, {QString::fromStdString(body.id), QStringLiteral("body")});
  }
  auto* joints = new QTreeWidgetItem(tree_, {QStringLiteral("joints")});
  joints->setExpanded(true);
  for (const auto& joint : model_->joints) {
    new QTreeWidgetItem(joints, {QString::fromStdString(joint.id), QStringLiteral("joint")});
  }

  properties_ = new QListWidget();
  timeline_ = new QSlider(Qt::Horizontal);
  timeline_->setRange(0, 60000);
  timeline_->setValue(0);
  step_label_ = new QLabel(QStringLiteral("t = 0.000 s"));

  pid_box_ = new QCheckBox(QStringLiteral("PID joint1"));
  pid_target_ = new QSlider(Qt::Horizontal);
  pid_target_->setRange(0, 100);  // 0.01 rad per tick
  connect(pid_box_, &QCheckBox::toggled, this, [this](bool on) { set_pid_enabled(on); });
  connect(pid_target_, &QSlider::valueChanged, this,
          [this](int value) { set_pid_target(static_cast<double>(value) / 100.0); });

  joint_torque_ = new QSlider(Qt::Horizontal);
  joint_torque_->setRange(-300, 300);  // 0.1 N*m per tick
  joint_torque_->setValue(0);
  auto* torque_label = new QLabel(QStringLiteral("joint1 torque: 0.0 N*m"));
  connect(joint_torque_, &QSlider::valueChanged, this, [this, torque_label](int value) {
    const double torque = static_cast<double>(value) / 10.0;
    set_joint_torque(0, torque);
    torque_label->setText(QStringLiteral("joint1 torque: %1 N*m").arg(torque, 0, 'f', 1));
  });

  play_button_ = new QPushButton(QStringLiteral("Play"));
  auto* reset_button = new QPushButton(QStringLiteral("Reset"));
  auto* step_button = new QPushButton(QStringLiteral("Step"));

  connect(play_button_, &QPushButton::clicked, this, [this] { toggle_play(); });
  connect(step_button, &QPushButton::clicked, this, [this] { advance(1); });
  connect(reset_button, &QPushButton::clicked, this, [this] {
    reset_dynamics();
    world_.reset();
    configure_environment();
    initialize_world();
    steps_ = 0;
    timeline_->setValue(0);
    update_scene();
    refresh_properties();
  });
  connect(timeline_, &QSlider::sliderMoved, this, &StudioWindow::on_timeline_moved);

  auto* timeline_panel = new QWidget();
  auto* timeline_layout = new QHBoxLayout(timeline_panel);
  timeline_layout->addWidget(play_button_);
  timeline_layout->addWidget(step_button);
  timeline_layout->addWidget(reset_button);
  timeline_layout->addWidget(timeline_, 1);
  timeline_layout->addWidget(step_label_);

  auto* splitter = new QSplitter(Qt::Horizontal);
  splitter->addWidget(tree_);
  splitter->addWidget(viewport);
  splitter->addWidget(properties_);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({220, 700, 260});

  auto* central = new QWidget();
  auto* layout = new QVBoxLayout(central);
  layout->addWidget(splitter, 1);
  layout->addWidget(timeline_panel);
  setCentralWidget(central);

  statusBar()->showMessage(QStringLiteral("model: %1").arg(QString::fromStdString(model_->name)));
}
void StudioWindow::reset_dynamics() {
  assembly_ = std::make_unique<srsp::dynamics::AssemblyDynamics>(*model_);
  q_ = assembly_->q();
  v_ = assembly_->v();
  tau_ = Eigen::VectorXd::Zero(assembly_->nv());
  pid_.reset();
}

void StudioWindow::configure_environment() {
  srsp::core::EnvironmentSpec spec;
  spec.earth.id = "earth";
  spec.earth.mu = 3.986004418e14;
  spec.earth.radius_m = 6.371e6;
  spec.earth.position_m = {0.0, 4.0e7, 0.0};
  world_.set_environment(spec);
}

void StudioWindow::initialize_world() {
  srsp::core::WorldEntity entity;
  entity.id = "entity/model";
  entity.mass_kg = 1.0;
  for (int axis = 0; axis < 3; ++axis) {
    entity.position_m[static_cast<std::size_t>(axis)] = q_[axis];
    entity.velocity_m_s[static_cast<std::size_t>(axis)] = v_[axis];
  }
  for (int axis = 0; axis < 4; ++axis) {
    entity.attitude[static_cast<std::size_t>(axis)] = q_[3 + axis];
  }
  entity.omega_body_rad_s = {v_[3], v_[4], v_[5]};
  std::string error;
  if (!world_.add_entity(entity, &error)) {
    statusBar()->showMessage(QString::fromStdString("world: " + error));
    return;
  }
  world_.set_mover_for(
      "entity/model", [this](srsp::core::WorldEntity* current, double dt,
                             const srsp::core::Vec3& gravity, std::string* mover_error) {
        const auto joints = static_cast<Eigen::Index>(model_->joints.size());
        for (Eigen::Index i = 0; i < joints && 6 + i < tau_.size(); ++i) {
          tau_[6 + i] = world_.joint_torque("entity/model", static_cast<std::size_t>(i));
        }
        if (pid_enabled_) {
          tau_[6] = pid_.update(pid_target_value_, q_[7], v_[6], dt);
        }
        assembly_->set_world_pose(srsp::core::to_world_pose(*current));
        assembly_->set_external_torque(tau_);
        if (!assembly_->step(gravity, dt, mover_error)) {
          return false;
        }
        q_ = assembly_->q();
        v_ = assembly_->v();
        assembly_->write_base(current);
        return true;
      });
}
void StudioWindow::set_pid_enabled(bool enabled) {
  pid_enabled_ = enabled;
  pid_.reset();
}

void StudioWindow::set_pid_target(double target) {
  pid_target_value_ = target;
}
bool StudioWindow::scene_matches_world() const {
  const srsp::core::EnvironmentSpec* environment = world_.environment();
  const bool present = environment != nullptr && environment->earth.radius_m > 0.0;
  if (present != scene_earth_.present) {
    return false;
  }
  if (!present) {
    return true;
  }
  for (int axis = 0; axis < 3; ++axis) {
    if (scene_earth_.position[static_cast<std::size_t>(axis)] !=
        environment->earth.position_m[static_cast<std::size_t>(axis)]) {
      return false;
    }
  }
  return scene_earth_.radius == environment->earth.radius_m;
}

double StudioWindow::joint_position(int joint) const {
  if (joint < 0 || 7 + joint >= q_.size()) {
    return 0.0;
  }
  return q_[7 + joint];
}
void StudioWindow::set_joint_torque(int joint, double value) {
  if (joint < 0 || static_cast<std::size_t>(joint) >= model_->joints.size()) {
    return;
  }
  srsp::core::WorldCommand command;
  command.entity = "entity/model";
  command.kind = srsp::core::WorldCommandKind::kJointTorque;
  command.joint = static_cast<std::size_t>(joint);
  command.value = value;
  world_.push_command(command);
}

double StudioWindow::commanded_joint_torque(int joint) const {
  if (joint < 0) {
    return 0.0;
  }
  return world_.joint_torque("entity/model", static_cast<std::size_t>(joint));
}
void StudioWindow::advance(int steps) {
  for (int i = 0; i < steps; ++i) {
    std::string error;
    if (!world_.step(kStepSeconds, &error)) {
      statusBar()->showMessage(QString::fromStdString("step failed: " + error));
      break;
    }
  }
  steps_ = static_cast<long long>(world_.step_index());
  timeline_->setValue(static_cast<int>(steps_ % 60001));
  step_label_->setText(
      QStringLiteral("t = %1 s").arg(static_cast<double>(steps_) * kStepSeconds, 0, 'f', 3));
  update_scene();
  refresh_properties();
}

bool StudioWindow::toggle_play() {
  playing_ = !playing_;
  play_button_->setText(playing_ ? QStringLiteral("Pause") : QStringLiteral("Play"));
  return playing_;
}

void StudioWindow::on_timeline_moved(int value) {
  // Scrubbing replays from t = 0 deterministically.
  reset_dynamics();
  steps_ = 0;
  world_.reset();
  configure_environment();
  initialize_world();
  advance(value);
}

void StudioWindow::update_scene() {
  srsp::render::Scene scene;
  const srsp::core::EnvironmentSpec* environment = world_.environment();
  if (environment != nullptr && environment->earth.radius_m > 0.0) {
    scene.has_earth = true;
    for (int axis = 0; axis < 3; ++axis) {
      scene.earth.position_m[static_cast<std::size_t>(axis)] =
          static_cast<float>(environment->earth.position_m[static_cast<std::size_t>(axis)]);
    }
    scene.earth.radius_m = static_cast<float>(environment->earth.radius_m);
    scene_earth_.present = true;
    scene_earth_.position = environment->earth.position_m;
    scene_earth_.radius = environment->earth.radius_m;
  } else {
    scene.has_earth = false;
    scene_earth_ = SceneEarth{};
  }
  scene.earth.color[0] = 0.15f;
  scene.earth.color[1] = 0.35f;
  scene.earth.color[2] = 0.75f;

  Eigen::VectorXd q_world = q_;
  for (int axis = 0; axis < 3; ++axis) {
    q_world[axis] = assembly_->world_pose().position_m[static_cast<std::size_t>(axis)];
  }
  const auto poses = assembly_->forward_kinematics(q_world);
  const auto& ids = assembly_->body_ids();
  for (std::size_t i = 0; i < poses.size(); ++i) {
    srsp::render::Sphere sphere;
    sphere.position_m[0] = poses[i].position.x();
    sphere.position_m[1] = poses[i].position.y();
    sphere.position_m[2] = poses[i].position.z();
    sphere.radius_m = i == 0 ? 0.6 : 0.18;
    sphere.mesh_uri = "box";
    const auto quaternion = quaternion_from_matrix(poses[i].rotation);
    for (std::size_t k = 0; k < 4; ++k) {
      sphere.orientation[k] = quaternion[k];
    }
    sphere.color[0] = i == 0 ? 0.9f : 0.4f;
    sphere.color[1] = i == 0 ? 0.7f : 0.8f;
    sphere.color[2] = i == 0 ? 0.2f : 0.4f;
    sphere.label = ids[i];
    scene.bodies.push_back(sphere);
  }
  mesh_bodies_ = static_cast<int>(scene.bodies.size());
  scene_ = scene;
  if (viewport_ != nullptr) {
    static_cast<Viewport*>(viewport_)->set_scene(scene);
  }
}

void StudioWindow::refresh_properties() {
  properties_->clear();
  properties_->addItem(QStringLiteral("model: %1").arg(QString::fromStdString(model_->name)));
  properties_->addItem(QStringLiteral("bodies: %1").arg(model_->bodies.size()));
  properties_->addItem(QStringLiteral("joints: %1").arg(model_->joints.size()));
  properties_->addItem(QStringLiteral("dof: %1").arg(assembly_->nv()));
  properties_->addItem(QStringLiteral("step: %1").arg(steps_));
  properties_->addItem(
      QStringLiteral("time: %1 s").arg(static_cast<double>(steps_) * kStepSeconds));
}

void StudioWindow::set_renderer_mode(bool use_rhi) {
  use_rhi_ = use_rhi;
  if (use_rhi_ && rhi_ == nullptr) {
    rhi_ = std::make_unique<srsp::render::RhiRenderer>();
    std::string error;
    if (!rhi_->initialize(nullptr, srsp::render::Viewport{640, 480}, &error)) {
      std::fprintf(stderr, "studio: rhi initialise failed: %s\n", error.c_str());
      rhi_.reset();
      use_rhi_ = false;
    }
  }
}

void StudioWindow::render_rhi_once() {
  if (!use_rhi_ || rhi_ == nullptr) {
    return;
  }
  rhi_->set_camera(studio_camera());
  rhi_->set_scene(scene_);
  const srsp::render::Viewport viewport{std::max(1, width()), std::max(1, height())};
  if (rhi_->resize(viewport)) {
    if (rhi_->render_frame(true)) {
      rhi_image_ = rhi_->readback();
      if (auto* view = dynamic_cast<Viewport*>(viewport_)) {
        view->set_rhi_image(rhi_image_);
      }
    }
  }
}

std::uint64_t StudioWindow::rhi_frames() const {
  return rhi_ != nullptr ? rhi_->frame_count() : 0;
}

int StudioWindow::mesh_body_count() const {
  return mesh_bodies_;
}

int StudioWindow::tree_body_count() const {
  const auto* root = tree_->topLevelItem(0);
  return root != nullptr ? root->childCount() : 0;
}

int StudioWindow::tree_joint_count() const {
  const auto* root = tree_->topLevelItem(1);
  return root != nullptr ? root->childCount() : 0;
}

int StudioWindow::timeline_maximum() const {
  return timeline_->maximum();
}

QString StudioWindow::properties_text() const {
  QStringList lines;
  for (int i = 0; i < properties_->count(); ++i) {
    lines << properties_->item(i)->text();
  }
  return lines.join('\n');
}

}  // namespace srsp::studio
