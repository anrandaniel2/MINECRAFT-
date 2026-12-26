#include <android/input.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "obsidian/core/math.hpp"
#include "obsidian/core/mesh.hpp"
#include "obsidian/render/pipeline.hpp"

namespace {

constexpr char kLogTag[] = "ObsidianAndroid";

void log_message(int priority, const std::string& message) {
  __android_log_print(priority, kLogTag, "%s", message.c_str());
}

obsidian::render::SceneSubmission cube_scene() {
  using namespace obsidian::core;
  Chunk chunk;
  chunk.at(0, 0, 0) = make_block(Block::stone);
  NeighbourChunks neighbours{};
  const auto mesh = mesh_chunk(chunk, neighbours, {0, 0, 0});
  obsidian::render::SceneSubmission scene;
  for (const auto& layer : mesh.layers) {
    const auto first = static_cast<std::uint32_t>(scene.vertices.size());
    for (const auto& source : layer.vertices) {
      obsidian::render::Vertex vertex{};
      vertex.position[0] = source.position.x;
      vertex.position[1] = source.position.y;
      vertex.position[2] = source.position.z;
      vertex.normal[0] = source.normal.x;
      vertex.normal[1] = source.normal.y;
      vertex.normal[2] = source.normal.z;
      vertex.uv[0] = source.uv.x;
      vertex.uv[1] = source.uv.y;
      vertex.material = source.material;
      const auto channel = [&](std::uint32_t shift) {
        const auto value = static_cast<std::uint8_t>((source.color >> shift) & 0xffU);
        return static_cast<std::uint8_t>(value * source.light);
      };
      vertex.color = static_cast<std::uint32_t>(channel(0)) |
                     (static_cast<std::uint32_t>(channel(8)) << 8) |
                     (static_cast<std::uint32_t>(channel(16)) << 16) |
                     (source.color & 0xff000000U);
      scene.vertices.push_back(vertex);
    }
    for (const auto index : layer.indices) scene.indices.push_back(first + index);
  }
  return scene;
}

obsidian::render::RenderExtent window_extent(ANativeWindow* window) {
  return {
      static_cast<std::uint32_t>(std::max(1, ANativeWindow_getWidth(window))),
      static_cast<std::uint32_t>(std::max(1, ANativeWindow_getHeight(window))),
      1.0f,
  };
}

struct AppState {
  android_app* app = nullptr;
  std::unique_ptr<obsidian::render::VulkanRenderer> renderer;
  obsidian::render::SceneSubmission scene;
  bool focused = true;
  bool touching = false;
  float last_touch_x = 0.0f;
  float last_touch_y = 0.0f;
  float yaw = 0.65f;
  float pitch = 0.25f;
  std::uint64_t frame = 0;
  std::uint64_t retry_frame = 0;
};

void destroy_renderer(AppState& state) {
  if (!state.renderer) return;
  std::string error;
  (void)state.renderer->wait_idle(error);
  state.renderer->shutdown();
  state.renderer.reset();
}

void initialize_renderer(AppState& state) {
  if (state.renderer || state.app->window == nullptr) return;
  auto renderer = std::make_unique<obsidian::render::VulkanRenderer>();
  std::string error;
  if (!renderer->create_surface(state.app->window, error)) {
    log_message(ANDROID_LOG_ERROR, "OBSIDIAN surface setup failed: " + error);
    state.retry_frame = state.frame + 60;
    return;
  }
  obsidian::render::GpuConfiguration configuration;
  configuration.headless = false;
  configuration.extent = window_extent(state.app->window);
  if (!renderer->initialize(configuration, error)) {
    log_message(ANDROID_LOG_ERROR, "OBSIDIAN renderer initialization failed: " + error);
    state.retry_frame = state.frame + 60;
    return;
  }
  state.renderer = std::move(renderer);
  log_message(ANDROID_LOG_INFO, "OBSIDIAN Android renderer ready: " + state.renderer->adapter_name());
}

void handle_command(android_app* app, int32_t command) {
  auto& state = *static_cast<AppState*>(app->userData);
  switch (command) {
    case APP_CMD_INIT_WINDOW:
      if (app->window != nullptr) initialize_renderer(state);
      break;
    case APP_CMD_TERM_WINDOW:
      destroy_renderer(state);
      state.retry_frame = 0;
      break;
    case APP_CMD_GAINED_FOCUS:
      state.focused = true;
      break;
    case APP_CMD_LOST_FOCUS:
      state.focused = false;
      break;
    case APP_CMD_CONFIG_CHANGED:
      if (state.renderer && app->window != nullptr) {
        std::string error;
        if (!state.renderer->resize(window_extent(app->window), error)) {
          log_message(ANDROID_LOG_WARN, "OBSIDIAN resize failed: " + error);
          destroy_renderer(state);
          state.retry_frame = state.frame + 30;
        }
      }
      break;
    case APP_CMD_DESTROY:
      destroy_renderer(state);
      break;
    default:
      break;
  }
}

int32_t handle_input(android_app* app, AInputEvent* event) {
  auto& state = *static_cast<AppState*>(app->userData);
  if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_MOTION) {
    const auto action = AMotionEvent_getAction(event) & AMOTION_EVENT_ACTION_MASK;
    if (action == AMOTION_EVENT_ACTION_DOWN) {
      state.touching = true;
      state.last_touch_x = AMotionEvent_getX(event, 0);
      state.last_touch_y = AMotionEvent_getY(event, 0);
      return 1;
    }
    if (action == AMOTION_EVENT_ACTION_MOVE && state.touching) {
      const float x = AMotionEvent_getX(event, 0);
      const float y = AMotionEvent_getY(event, 0);
      state.yaw += (x - state.last_touch_x) * 0.01f;
      state.pitch = obsidian::core::clamp(state.pitch + (y - state.last_touch_y) * 0.01f,
                                          -1.2f, 1.2f);
      state.last_touch_x = x;
      state.last_touch_y = y;
      return 1;
    }
    if (action == AMOTION_EVENT_ACTION_UP || action == AMOTION_EVENT_ACTION_CANCEL) {
      state.touching = false;
      return 1;
    }
  } else if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY) {
    const auto key = AKeyEvent_getKeyCode(event);
    const auto action = AKeyEvent_getAction(event);
    if (key == AKEYCODE_BACK && action == AKEY_EVENT_ACTION_UP) {
      ANativeActivity_finish(app->activity);
      return 1;
    }
  }
  return 0;
}

void render_frame(AppState& state) {
  if (!state.renderer || state.app->window == nullptr || !state.focused) return;
  const auto extent = window_extent(state.app->window);
  if (extent.width != state.renderer->extent().width || extent.height != state.renderer->extent().height) {
    std::string error;
    if (!state.renderer->resize(extent, error)) {
      log_message(ANDROID_LOG_WARN, "OBSIDIAN frame resize failed: " + error);
      destroy_renderer(state);
      state.retry_frame = state.frame + 30;
      return;
    }
  }
  state.yaw += 0.006f;
  using namespace obsidian::core;
  const Vec3 center{0.5f, 0.5f, 0.5f};
  const Mat4 model = translation(center) * rotation_y(state.yaw) * rotation_x(state.pitch) *
                     translation(-center);
  const Mat4 view = look_at({3.0f, 2.0f, 4.0f}, center);
  const Mat4 projection = perspective(radians(70.0f),
      static_cast<float>(extent.width) / static_cast<float>(extent.height),
      kNearPlane, 1024.0f);
  const Mat4 view_projection = projection * view * model;
  std::string error;
  if (!state.renderer->render(state.scene, view_projection.m, error)) {
    log_message(ANDROID_LOG_ERROR, "OBSIDIAN Android frame failed: " + error);
    destroy_renderer(state);
    state.retry_frame = state.frame + 60;
  }
}

}  // namespace

void android_main(android_app* app) {
  AppState state;
  state.app = app;
  state.scene = cube_scene();
  app->userData = &state;
  app->onAppCmd = handle_command;
  app->onInputEvent = handle_input;

  while (app->destroyRequested == 0) {
    int events = 0;
    android_poll_source* source = nullptr;
    while (ALooper_pollOnce(16, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
      if (source != nullptr) source->process(app, source);
      if (app->destroyRequested != 0) break;
    }
    if (app->destroyRequested != 0) break;
    if (!state.renderer && state.app->window != nullptr && state.frame >= state.retry_frame)
      initialize_renderer(state);
    render_frame(state);
    ++state.frame;
  }
  destroy_renderer(state);
}
