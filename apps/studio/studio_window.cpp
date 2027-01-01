/**
 * @file studio_window.cpp
 * @brief Four-panel studio shell wired to the dynamics and renderer.
 */
#include "studio_window.hpp"

#include <array>
#include <cmath>
#include <string>
#include <vector>

#include <QCheckBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStatusBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdlib>
#include <nlohmann/json.hpp>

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

  void set_overlay_text(QString text) {
    overlay_ = std::move(text);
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
    if (!overlay_.isEmpty()) {
      painter.drawText(12, 56, overlay_);
    }
  }

 private:
  QtRenderer* renderer_ = nullptr;
  srsp::render::Scene scene_{};
  QImage rhi_image_{};
  QString overlay_;
};

srsp_status SRSP_CALL studio_spice_alloc(void* /*user*/, uint64_t size, uint64_t /*alignment*/,
                                         void** out) {
  if (out == nullptr) {
    return SRSP_E_INVALID_ARGUMENT;
  }
  *out = std::malloc(static_cast<size_t>(size == 0 ? 1 : size));
  return *out != nullptr ? SRSP_OK : SRSP_E_OUT_OF_MEMORY;
}

void SRSP_CALL studio_spice_free(void* /*user*/, void* pointer) {
  std::free(pointer);
}

void SRSP_CALL studio_spice_log(void* /*user*/, int32_t /*level*/, srsp_str /*message*/) {}

srsp_host_v1 studio_spice_services() {
  srsp_host_v1 services{};
  services.struct_size = sizeof(srsp_host_v1);
  services.alloc = studio_spice_alloc;
  services.free = studio_spice_free;
  services.log = studio_spice_log;
  return services;
}

std::vector<std::string> split_kernel_list(const std::string& text) {
  std::vector<std::string> kernels;
  std::string current;
  for (const char character : text) {
    if (character == ';') {
      if (!current.empty()) {
        kernels.push_back(current);
      }
      current.clear();
    } else if (character != '\r' && character != '\n') {
      current.push_back(character);
    }
  }
  if (!current.empty()) {
    kernels.push_back(current);
  }
  return kernels;
}

std::string studio_env(const char* name, const std::string& fallback = {}) {
  const char* value = std::getenv(name);
  return value != nullptr ? std::string(value) : fallback;
}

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
  const std::string spice_manifest_env = studio_env("SRSP_SPICE_MANIFEST");
  if (!spice_manifest_env.empty()) {
    std::vector<std::string> kernels = split_kernel_list(studio_env("SRSP_SPICE_KERNELS"));
    if (kernels.empty()) {
      const std::string lsk = studio_env("SRSP_SPICE_LSK");
      const std::string spk = studio_env("SRSP_SPICE_SPK");
      if (!lsk.empty() && !spk.empty()) {
        kernels = {lsk, spk};
      }
    }
    std::string error;
    const double et0 = std::atof(studio_env("SRSP_SPICE_ET0", "0").c_str());
    const std::string observer = studio_env("SRSP_SPICE_OBSERVER", "EARTH");
    (void)enable_spice(spice_manifest_env, kernels, et0, observer, &error);
  }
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
  demo_button_ = new QPushButton(QStringLiteral("Run demo (5 s)"));
  demo_progress_ = new QProgressBar();
  demo_progress_->setRange(0, 100);
  demo_progress_->setValue(0);
  demo_progress_->setTextVisible(false);
  demo_progress_->setMaximumWidth(160);
  demo_label_ = new QLabel(QStringLiteral("demo: idle"));
  timeline_layout->addWidget(demo_button_);
  timeline_layout->addWidget(demo_progress_);
  timeline_layout->addWidget(demo_label_);
  connect(demo_button_, &QPushButton::clicked, this, [this] { start_demo_run(5000); });

  auto* spice_panel = new QWidget();
  auto* spice_layout = new QVBoxLayout(spice_panel);
  spice_layout->setContentsMargins(4, 2, 4, 2);
  spice_layout->addWidget(
      new QLabel(QStringLiteral("SPICE ephemeris (optional plugin, default off)")));
  auto* manifest_row = new QHBoxLayout();
  manifest_row->addWidget(new QLabel(QStringLiteral("manifest")));
  spice_manifest_edit_ = new QLineEdit();
  spice_manifest_edit_->setPlaceholderText(
      QStringLiteral("path/to/org.srsp.env.spice/plugin.json"));
  manifest_row->addWidget(spice_manifest_edit_, 1);
  auto* manifest_browse = new QPushButton(QStringLiteral("Browse..."));
  manifest_row->addWidget(manifest_browse);
  spice_layout->addLayout(manifest_row);
  auto* kernels_row = new QHBoxLayout();
  kernels_row->addWidget(new QLabel(QStringLiteral("kernels (lsk;spk)")));
  spice_kernels_edit_ = new QLineEdit();
  spice_kernels_edit_->setPlaceholderText(
      QStringLiteral("path/latest_leapseconds.tls;path/de440s.bsp"));
  kernels_row->addWidget(spice_kernels_edit_, 1);
  auto* kernels_browse = new QPushButton(QStringLiteral("Browse..."));
  kernels_row->addWidget(kernels_browse);
  spice_layout->addLayout(kernels_row);
  auto* controls_row = new QHBoxLayout();
  controls_row->addWidget(new QLabel(QStringLiteral("et0 (TDB s)")));
  spice_et0_edit_ = new QLineEdit(QStringLiteral("0"));
  spice_et0_edit_->setMaximumWidth(120);
  controls_row->addWidget(spice_et0_edit_);
  controls_row->addWidget(new QLabel(QStringLiteral("observer")));
  spice_observer_edit_ = new QLineEdit(QStringLiteral("EARTH"));
  spice_observer_edit_->setMaximumWidth(90);
  controls_row->addWidget(spice_observer_edit_);
  spice_box_ = new QCheckBox(QStringLiteral("Use SPICE"));
  controls_row->addWidget(spice_box_);
  auto* spice_apply = new QPushButton(QStringLiteral("Load / Apply"));
  controls_row->addWidget(spice_apply);
  spice_label_ = new QLabel(QStringLiteral("SPICE: off"));
  controls_row->addWidget(spice_label_, 1);
  spice_layout->addLayout(controls_row);

  spice_manifest_edit_->setText(QString::fromLocal8Bit(studio_env("SRSP_SPICE_MANIFEST").c_str()));
  std::string kernels_env = studio_env("SRSP_SPICE_KERNELS");
  if (kernels_env.empty()) {
    const std::string lsk = studio_env("SRSP_SPICE_LSK");
    const std::string spk = studio_env("SRSP_SPICE_SPK");
    if (!lsk.empty() && !spk.empty()) {
      kernels_env = lsk + ";" + spk;
    }
  }
  spice_kernels_edit_->setText(QString::fromLocal8Bit(kernels_env.c_str()));
  spice_et0_edit_->setText(QString::fromLocal8Bit(studio_env("SRSP_SPICE_ET0", "0").c_str()));
  spice_observer_edit_->setText(
      QString::fromLocal8Bit(studio_env("SRSP_SPICE_OBSERVER", "EARTH").c_str()));
  connect(manifest_browse, &QPushButton::clicked, this, [this] {
    const QString file =
        QFileDialog::getOpenFileName(this, QStringLiteral("Select SPICE plugin manifest"), {},
                                     QStringLiteral("plugin.json (*.json);;All files (*)"));
    if (!file.isEmpty()) {
      spice_manifest_edit_->setText(file);
    }
  });
  connect(kernels_browse, &QPushButton::clicked, this, [this] {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Select SPICE kernels"), {},
        QStringLiteral("SPICE kernels (*.tls *.bsp *.bpc *.tf *.tpc);;All files (*)"));
    if (!files.isEmpty()) {
      spice_kernels_edit_->setText(files.join(QLatin1Char(';')));
    }
  });
  connect(spice_apply, &QPushButton::clicked, this, [this] { apply_spice_from_ui(); });
  connect(spice_box_, &QCheckBox::toggled, this, [this](bool on) {
    if (on) {
      apply_spice_from_ui();
    } else {
      disable_spice();
    }
  });

  auto* splitter = new QSplitter(Qt::Horizontal);
  splitter->addWidget(tree_);
  splitter->addWidget(viewport);
  splitter->addWidget(properties_);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({220, 700, 260});

  auto* central = new QWidget();
  auto* layout = new QVBoxLayout(central);
  layout->addWidget(splitter, 1);
  layout->addWidget(spice_panel);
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

bool StudioWindow::enable_spice(const std::string& manifest,
                                const std::vector<std::string>& kernels, double et0,
                                const std::string& observer, std::string* error) {
  if (spice_enabled_) {
    world_.clear_ephemeris_provider();
  }
  spice_host_.reset();
  spice_enabled_ = false;
  spice_provider_calls_ = 0;

  const auto fail = [&](const std::string& message) {
    spice_status_ = "SPICE: " + message;
    if (error != nullptr) {
      *error = message;
    }
    if (spice_label_ != nullptr) {
      spice_label_->setText(QString::fromStdString(spice_status_));
    }
    if (spice_box_ != nullptr) {
      QSignalBlocker blocker(spice_box_);
      spice_box_->setChecked(false);
    }
    statusBar()->showMessage(QString::fromStdString(spice_status_));
    return false;
  };
  if (manifest.empty()) {
    return fail("manifest path is empty");
  }
  if (kernels.empty()) {
    return fail("at least one kernel path is required");
  }

  spice_host_ = std::make_unique<srsp::core::PluginHost>(studio_spice_services());
  srsp_error plugin_error{};
  if (spice_host_->load_with_manifest(manifest, &plugin_error) != SRSP_OK) {
    const std::string message = plugin_error.message != nullptr ? plugin_error.message : "unknown";
    spice_host_.reset();
    return fail("load failed: " + message);
  }
  const nlohmann::json config{{"kernels", kernels}};
  const std::string config_text = config.dump();
  const srsp_str config_str{config_text.data(), config_text.size()};
  if (spice_host_->init(config_str, &plugin_error) != SRSP_OK) {
    const std::string message = plugin_error.message != nullptr ? plugin_error.message : "unknown";
    spice_host_.reset();
    return fail("init failed: " + message);
  }

  spice_et0_ = et0;
  spice_observer_ = observer.empty() ? "EARTH" : observer;
  world_.set_ephemeris_provider([this](const std::string& body, double time_s,
                                       srsp::core::World::EphemerisBodyState* out,
                                       std::string* provider_error) {
    if (out == nullptr) {
      if (provider_error != nullptr) {
        *provider_error = "missing state output";
      }
      return false;
    }
    ++spice_provider_calls_;
    const auto set_status = [this](const char* prefix) {
      spice_status_ =
          std::string("SPICE: ") + prefix + " calls=" + std::to_string(spice_provider_calls_);
    };
    if (body == spice_observer_) {
      out->position_m = {};
      out->velocity_m_s = {};
      set_status("active");
      return true;
    }
    const nlohmann::json request{{"target", body},
                                 {"observer", spice_observer_},
                                 {"frame", "J2000"},
                                 {"abcorr", "NONE"},
                                 {"et", spice_et0_ + time_s}};
    const std::string request_text = request.dump();
    const std::string method = "ephemeris.state";
    srsp_buffer response{};
    srsp_error call_error{};
    const srsp_status call_status = spice_host_->call(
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
      const std::string message =
          call_error.message != nullptr ? call_error.message : "SPICE plugin call failed";
      spice_status_ = "SPICE: error: " + message;
      if (provider_error != nullptr) {
        *provider_error = message;
      }
      return false;
    }
    try {
      const nlohmann::json reply = nlohmann::json::parse(response_text);
      if (!reply.contains("position_m") || !reply.contains("velocity_m_s") ||
          !reply["position_m"].is_array() || reply["position_m"].size() != 3 ||
          !reply["velocity_m_s"].is_array() || reply["velocity_m_s"].size() != 3) {
        const std::string message = "SPICE plugin reply missing position_m/velocity_m_s";
        spice_status_ = "SPICE: error: " + message;
        if (provider_error != nullptr) {
          *provider_error = message;
        }
        return false;
      }
      for (int axis = 0; axis < 3; ++axis) {
        const auto index = static_cast<std::size_t>(axis);
        out->position_m[index] = reply["position_m"][index].get<double>();
        out->velocity_m_s[index] = reply["velocity_m_s"][index].get<double>();
      }
      set_status("active");
      return true;
    } catch (const std::exception& exception) {
      const std::string message = std::string("invalid SPICE plugin reply: ") + exception.what();
      spice_status_ = "SPICE: error: " + message;
      if (provider_error != nullptr) {
        *provider_error = message;
      }
      return false;
    }
  });

  spice_enabled_ = true;
  spice_status_ = "SPICE: active calls=0";
  if (spice_label_ != nullptr) {
    spice_label_->setText(QString::fromStdString(spice_status_));
  }
  if (spice_box_ != nullptr) {
    QSignalBlocker blocker(spice_box_);
    spice_box_->setChecked(true);
  }
  if (error != nullptr) {
    error->clear();
  }
  statusBar()->showMessage(QString::fromStdString(spice_status_));
  if (properties_ != nullptr) {
    refresh_properties();
  }
  return true;
}

void StudioWindow::disable_spice() {
  world_.clear_ephemeris_provider();
  spice_enabled_ = false;
  spice_host_.reset();
  spice_status_ = "SPICE: off";
  if (spice_label_ != nullptr) {
    spice_label_->setText(QString::fromStdString(spice_status_));
  }
  if (spice_box_ != nullptr) {
    QSignalBlocker blocker(spice_box_);
    spice_box_->setChecked(false);
  }
  statusBar()->showMessage(QString::fromStdString(spice_status_));
  if (properties_ != nullptr) {
    refresh_properties();
  }
}

void StudioWindow::apply_spice_from_ui() {
  if (spice_manifest_edit_ == nullptr || spice_kernels_edit_ == nullptr ||
      spice_et0_edit_ == nullptr || spice_observer_edit_ == nullptr) {
    return;
  }
  const std::string manifest = spice_manifest_edit_->text().trimmed().toStdString();
  const std::vector<std::string> kernels =
      split_kernel_list(spice_kernels_edit_->text().toStdString());
  const double et0 = std::atof(spice_et0_edit_->text().trimmed().toStdString().c_str());
  const std::string observer = spice_observer_edit_->text().trimmed().toStdString();
  std::string error;
  (void)enable_spice(manifest, kernels, et0, observer, &error);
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
  bool step_failed = false;
  for (int i = 0; i < steps; ++i) {
    std::string error;
    if (!world_.step(kStepSeconds, &error)) {
      statusBar()->showMessage(QString::fromStdString("step failed: " + error));
      step_failed = true;
      break;
    }
  }
  steps_ = static_cast<long long>(world_.step_index());
  if (step_failed) {
    demo_active_ = false;
    playing_ = false;
    if (play_button_ != nullptr) {
      play_button_->setText(QStringLiteral("Play"));
    }
  } else if (demo_active_ && steps_ >= demo_target_steps_) {
    demo_active_ = false;
    playing_ = false;
    if (play_button_ != nullptr) {
      play_button_->setText(QStringLiteral("Play"));
    }
    statusBar()->showMessage(
        QStringLiteral("demo complete: %1 ms simulated").arg(demo_target_steps_));
  }
  update_demo_progress();
  if (spice_label_ != nullptr) {
    spice_label_->setText(QString::fromStdString(spice_status_));
  }
  timeline_->setValue(static_cast<int>(steps_ % 60001));
  step_label_->setText(
      QStringLiteral("t = %1 s").arg(static_cast<double>(steps_) * kStepSeconds, 0, 'f', 3));
  update_scene();
  refresh_properties();
}

void StudioWindow::start_demo_run(int steps) {
  if (steps <= 0) {
    return;
  }
  reset_dynamics();
  world_.reset();
  configure_environment();
  initialize_world();
  steps_ = 0;
  if (timeline_ != nullptr) {
    timeline_->setValue(0);
  }
  pid_target_value_ = 0.2;
  if (pid_target_ != nullptr) {
    QSignalBlocker blocker(pid_target_);
    pid_target_->setValue(20);
  }
  set_pid_enabled(true);
  if (pid_box_ != nullptr) {
    QSignalBlocker blocker(pid_box_);
    pid_box_->setChecked(true);
  }
  set_joint_torque(0, 0.0);
  demo_active_ = true;
  demo_target_steps_ = steps;
  playing_ = true;
  if (play_button_ != nullptr) {
    play_button_->setText(QStringLiteral("Pause"));
  }
  update_demo_progress();
  update_scene();
  refresh_properties();
  statusBar()->showMessage(QStringLiteral("demo run: %1 ms (PID joint1 -> 0.2 rad)").arg(steps));
}

void StudioWindow::update_demo_progress() {
  if (demo_label_ == nullptr || demo_progress_ == nullptr) {
    return;
  }
  if (demo_target_steps_ <= 0) {
    demo_label_->setText(QStringLiteral("demo: idle"));
    demo_progress_->setValue(0);
    return;
  }
  const long long current = static_cast<long long>(world_.step_index());
  const long long total = demo_target_steps_;
  const int percent = static_cast<int>(std::min<long long>(100, current * 100 / total));
  demo_progress_->setValue(percent);
  const QString state =
      demo_active_ ? QStringLiteral("running")
                   : (current >= total ? QStringLiteral("done") : QStringLiteral("stopped"));
  demo_label_->setText(QStringLiteral("demo: %1 %2/%3 ms").arg(state).arg(current).arg(total));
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
    QString overlay = QString::fromStdString(spice_status_);
    if (demo_target_steps_ > 0) {
      overlay += QStringLiteral(" | demo %1/%2 ms")
                     .arg(static_cast<long long>(world_.step_index()))
                     .arg(demo_target_steps_);
    }
    static_cast<Viewport*>(viewport_)->set_overlay_text(overlay);
  }
}

void StudioWindow::refresh_properties() {
  properties_->clear();
  properties_->addItem(QStringLiteral("model: %1").arg(QString::fromStdString(model_->name)));
  properties_->addItem(QStringLiteral("bodies: %1").arg(model_->bodies.size()));
  properties_->addItem(QStringLiteral("joints: %1").arg(model_->joints.size()));
  properties_->addItem(QStringLiteral("dof: %1").arg(assembly_->nv()));
  properties_->addItem(QStringLiteral("step: %1").arg(steps_));
  properties_->addItem(QStringLiteral("spice: %1").arg(QString::fromStdString(spice_status_)));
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
