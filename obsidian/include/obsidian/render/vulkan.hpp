#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <obsidian/assets/assets.hpp>
#include <obsidian/ui/theme.hpp>

namespace obsidian::render {

struct Options {
    std::uint32_t width{1280}, height{720};
    bool validation{};
};
struct Statistics {
    std::string device, driver;
    std::uint32_t api_version{};
    double frame_ms{};
};

class Renderer {
  public:
    explicit Renderer(Options options = {});
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    [[nodiscard]] assets::Image render(const ui::Scene& scene);
    [[nodiscard]] Statistics statistics() const;
    void resize(std::uint32_t width, std::uint32_t height);
    void set_surface(void* native_window, void* native_display = nullptr);
    bool present(const ui::Scene& scene);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] assets::Image panorama(int side, float aspect, float seconds = 0.f);

} // namespace obsidian::render
