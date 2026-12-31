/**
 * @file studio_window.hpp
 * @brief Studio shell with the four M1 panels: scene tree, properties,
 *        timeline and viewport.
 *
 * The window owns the simulation state so the timeline can advance it; the
 * renderer only receives a Scene every frame. Introspection helpers exist so
 * the headless self-test can assert the panel wiring without a display.
 */
#ifndef SRSP_STUDIO_STUDIO_WINDOW_HPP
#define SRSP_STUDIO_STUDIO_WINDOW_HPP

#include <srsp/core/world.hpp>
#include <srsp/dynamics/assembly_dynamics.hpp>
#include <srsp/dynamics/control.hpp>
#include <srsp/dynamics/rigid_body.hpp>
#include <srsp/model/srm.hpp>
#include <srsp/render/scene.hpp>

#include <cstdint>
#include <memory>
#include <string>

#include <QImage>
#include <QMainWindow>
#include <QPoint>
#include <QString>
#include <rhi_renderer.hpp>

#include "qt_renderer.hpp"

class QLabel;
class QListWidget;
class QPushButton;
class QCheckBox;
class QSlider;
class QTreeWidget;

namespace srsp::studio {

/** @brief Main window: panels + a tiny playback loop over a loaded model. */
class StudioWindow final : public QMainWindow {
 public:
  /**
   * @brief Builds the panels for @p model.
   * @param renderer Renderer used by the viewport widget (not owned).
   * @param model Validated SRM model; dynamics is constructed from it.
   */
  StudioWindow(QtRenderer* renderer, const srsp::model::Model& model, QWidget* parent = nullptr);
  ~StudioWindow() override;

  /** @brief Advances the simulation by @p steps fixed 1 ms steps. */
  void advance(int steps);

  /** @brief Toggles playback; returns the new state. */
  bool toggle_play();

  // Introspection for the headless self-test.
  [[nodiscard]] int tree_body_count() const;
  /** @brief Switches the viewport between the Qt painter and the RHI backend. */
  void set_renderer_mode(bool use_rhi);

  /** @brief Renders one RHI frame into the offscreen target (tests/bench). */
  void render_rhi_once();

  /** @brief True when the hybrid overlay has an RHI frame to blit. */
  [[nodiscard]] bool rhi_overlay_ready() const noexcept { return !rhi_image_.isNull(); }

  /** @brief Frames rendered by the RHI backend (0 when not in use). */
  [[nodiscard]] std::uint64_t rhi_frames() const;

  /** @brief Sets the orbit camera (yaw/pitch in degrees, distance in metres). */
  void set_orbit_camera(double yaw_deg, double pitch_deg, double distance);

  /** @brief Picks the entity under a normalised device coordinate. */
  [[nodiscard]] QString pick_at(double ndc_x, double ndc_y) const;

  /** @brief Bodies rendered with a mesh (procedural box) in the current scene. */
  [[nodiscard]] int mesh_body_count() const;
  [[nodiscard]] int tree_joint_count() const;

  /** @brief Queues a joint torque command for the next step (N*m). */
  void set_joint_torque(int joint, double value);

  /** @brief Enables or disables the built-in PID on joint 1. */
  void set_pid_enabled(bool enabled);

  /** @brief Sets the joint 1 target in radians. */
  void set_pid_target(double target);

  /** @brief Joint position in radians (q[7 + joint]). */
  [[nodiscard]] double joint_position(int joint) const;

  /** @brief The Studio model WorldPose (inertial base translation, local mode). */
  [[nodiscard]] const srsp::core::WorldPose& model_world_pose() const noexcept {
    return assembly_->world_pose();
  }

  /** @brief Last joint torque applied to the world. */
  [[nodiscard]] double commanded_joint_torque(int joint) const;

  /** @brief True when the rendered earth equals the world environment instance. */
  [[nodiscard]] bool scene_matches_world() const;
  [[nodiscard]] bool playing() const noexcept { return playing_; }
  [[nodiscard]] int timeline_maximum() const;
  [[nodiscard]] long long step_count() const noexcept {
    return static_cast<long long>(world_.step_index());
  }
  [[nodiscard]] QString properties_text() const;

 private:
  void build_panels();
  void refresh_properties();
  void update_scene();
  void on_timeline_moved(int value);
  void apply_camera();
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;

  QtRenderer* renderer_ = nullptr;
  std::unique_ptr<srsp::render::RhiRenderer> rhi_;
  bool use_rhi_ = false;
  srsp::render::Scene scene_{};
  std::unique_ptr<srsp::model::Model> model_;
  void reset_dynamics();
  void configure_environment();
  void initialize_world();

  srsp::core::World world_;
  std::unique_ptr<srsp::dynamics::AssemblyDynamics> assembly_;
  Eigen::VectorXd q_;
  Eigen::VectorXd v_;
  Eigen::VectorXd tau_;

  QWidget* viewport_ = nullptr;
  QImage rhi_image_;  ///< Last RHI readback, painted under the 2D overlay.
  QTreeWidget* tree_ = nullptr;
  QListWidget* properties_ = nullptr;
  struct SceneEarth {
    bool present = false;
    std::array<double, 3> position{};
    double radius = 0.0;
  };

  SceneEarth scene_earth_{};
  QSlider* timeline_ = nullptr;
  QSlider* joint_torque_ = nullptr;
  QCheckBox* pid_box_ = nullptr;
  QSlider* pid_target_ = nullptr;
  bool pid_enabled_ = false;
  double pid_target_value_ = 0.0;
  srsp::dynamics::PidController pid_{{40.0, 1.0, 5.0}, 30.0};
  QLabel* step_label_ = nullptr;
  QPushButton* play_button_ = nullptr;
  bool playing_ = false;
  long long steps_ = 0;
  int mesh_bodies_ = 0;
  double yaw_deg_ = 0.0;
  double pitch_deg_ = 0.0;
  double distance_m_ = 12.0;
  bool dragging_ = false;
  QPoint last_mouse_;
  QString picked_;
};

}  // namespace srsp::studio

#endif  // SRSP_STUDIO_STUDIO_WINDOW_HPP
