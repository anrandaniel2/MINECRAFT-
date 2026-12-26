// Obsidian core utilities: math, hashing, clocks and a bounded worker pool.
//
// Everything in this header is dependency-free so it can be used by every
// subsystem (including the Android shared library) without platform linkage.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace obsidian {

inline constexpr const char* kProductName = "Obsidian";
inline constexpr const char* kProductVersion = "0.1.0";
inline constexpr int kBedrockProtocol = 2259;
inline constexpr const char* kBedrockGameVersion = "1.26.70";

template <typename T>
[[nodiscard]] constexpr T clampv(T value, T lo, T hi) {
    return value < lo ? lo : (value > hi ? hi : value);
}
[[nodiscard]] inline float clampf(float v, float lo, float hi) { return clampv(v, lo, hi); }
[[nodiscard]] inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
[[nodiscard]] inline float saturate(float v) { return clampf(v, 0.0F, 1.0F); }
[[nodiscard]] inline float degToRad(float d) { return d * 0.017453292519943295F; }
[[nodiscard]] inline float radToDeg(float r) { return r * 57.29577951308232F; }

// Deterministic bit-mixing hash (splitmix64 finalizer) used for chunk keys,
// pack identity and test goldens.
[[nodiscard]] inline uint64_t hash64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
[[nodiscard]] inline uint64_t fnv1a64(std::span<const uint8_t> data) {
    uint64_t h = 1469598103934665603ULL;
    for (uint8_t b : data) {
        h ^= b;
        h *= 1099511628211ULL;
    }
    return h;
}
[[nodiscard]] inline uint64_t fnv1a64(std::string_view s) {
    return fnv1a64(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

// SHA-256 (FIPS 180-4), implemented for Unix endpoint fallback names and
// resource-pack digest verification. Output is 32 bytes.
std::array<uint8_t, 32> sha256(std::span<const uint8_t> data);
std::string toHex(std::span<const uint8_t> data);

struct Vec2 {
    float x = 0.0F, y = 0.0F;
    constexpr Vec2() = default;
    constexpr Vec2(float x_, float y_) : x(x_), y(y_) {}
    Vec2 operator+(Vec2 o) const { return {x + o.x, y + o.y}; }
    Vec2 operator-(Vec2 o) const { return {x - o.x, y - o.y}; }
    Vec2 operator*(float s) const { return {x * s, y * s}; }
};
struct Vec3 {
    float x = 0.0F, y = 0.0F, z = 0.0F;
    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3& operator+=(Vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
};
[[nodiscard]] inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
[[nodiscard]] inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
[[nodiscard]] inline Vec3 normalize(Vec3 a) {
    float l = length(a);
    return l > 1e-9F ? a * (1.0F / l) : Vec3{0.0F, 1.0F, 0.0F};
}

struct Vec4 {
    float x = 0.0F, y = 0.0F, z = 0.0F, w = 0.0F;
    constexpr Vec4() = default;
    constexpr Vec4(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
};

struct DVec3 {
    double x = 0.0, y = 0.0, z = 0.0;
    DVec3() = default;
    DVec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
    [[nodiscard]] Vec3 toFloat() const { return {float(x), float(y), float(z)}; }
    static DVec3 fromFloat(Vec3 v) { return {v.x, v.y, v.z}; }
};

// Column-major 4x4 matrix matching Vulkan/GLSL mat4 layout.
struct Mat4 {
    std::array<float, 16> m{};
    static Mat4 identity() {
        Mat4 r{};
        r.m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        return r;
    }
    // Right-handed perspective with Vulkan depth range [0,1] and flipped Y.
    static Mat4 perspective(float fovRad, float aspect, float nearPlane, float farPlane) {
        Mat4 r{};
        float f = 1.0F / std::tan(fovRad * 0.5F);
        float a = aspect == 0.0F ? 1.0F : aspect;
        r.m[0] = f / a;
        r.m[5] = -f;
        r.m[10] = farPlane / (nearPlane - farPlane);
        r.m[11] = -1.0F;
        r.m[14] = (nearPlane * farPlane) / (nearPlane - farPlane);
        return r;
    }
    static Mat4 orthographic(float left, float right, float bottom, float top, float nearPlane, float farPlane) {
        Mat4 r{};
        r.m[0] = 2.0F / (right - left);
        r.m[5] = 2.0F / (top - bottom);
        r.m[10] = 1.0F / (nearPlane - farPlane);
        r.m[12] = -(right + left) / (right - left);
        r.m[13] = -(top + bottom) / (top - bottom);
        r.m[14] = nearPlane / (nearPlane - farPlane);
        r.m[15] = 1.0F;
        return r;
    }
    static Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up) {
        Vec3 f = normalize(target - eye);
        Vec3 s = normalize(cross(f, up));
        Vec3 u = cross(s, f);
        Mat4 r = identity();
        r.m[0] = s.x;  r.m[4] = s.y;  r.m[8] = s.z;
        r.m[1] = u.x;  r.m[5] = u.y;  r.m[9] = u.z;
        r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
        r.m[12] = -dot(s, eye);
        r.m[13] = -dot(u, eye);
        r.m[14] = dot(f, eye);
        return r;
    }
    static Mat4 translation(Vec3 t) {
        Mat4 r = identity();
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }
    static Mat4 scale(float sx, float sy, float sz) {
        Mat4 r{};
        r.m[0] = sx; r.m[5] = sy; r.m[10] = sz; r.m[15] = 1.0F;
        return r;
    }
    [[nodiscard]] Mat4 operator*(const Mat4& o) const {
        Mat4 r{};
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row) {
                float sum = 0.0F;
                for (int k = 0; k < 4; ++k) sum += m[k * 4 + row] * o.m[col * 4 + k];
                r.m[col * 4 + row] = sum;
            }
        return r;
    }
    [[nodiscard]] Vec3 transformPoint(Vec3 p) const {
        float x = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
        float y = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
        float z = m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14];
        float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (w != 0.0F && w != 1.0F) { x /= w; y /= w; z /= w; }
        return {x, y, z};
    }
};

struct Rect2f {
    float x = 0.0F, y = 0.0F, w = 0.0F, h = 0.0F;
    [[nodiscard]] float right() const { return x + w; }
    [[nodiscard]] float bottom() const { return y + h; }
    [[nodiscard]] bool contains(Vec2 p) const {
        return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h;
    }
    [[nodiscard]] bool empty() const { return w <= 0.0F || h <= 0.0F; }
};

struct Color {
    uint8_t r = 255, g = 255, b = 255, a = 255;
    constexpr Color() = default;
    constexpr Color(uint8_t r_, uint8_t g_, uint8_t b_, uint8_t a_ = 255) : r(r_), g(g_), b(b_), a(a_) {}
    static constexpr Color rgb(uint32_t v) {
        return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v), 255};
    }
    static constexpr Color rgba(uint32_t v, uint8_t alpha) {
        return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v), alpha};
    }
    [[nodiscard]] constexpr uint32_t packed() const {
        return (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
    }
    bool operator==(const Color&) const = default;
};

// Monotonic clock helpers (seconds as double for accumulators).
[[nodiscard]] inline double nowSeconds() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}
[[nodiscard]] inline uint64_t nowMillis() {
    using namespace std::chrono;
    return uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// Fixed-size worker pool with a bounded queue. Used for chunk decode/meshing
// off the render thread. submit() rejects work when stopped or saturated so
// the simulation thread never blocks on meshing.
class ThreadPool {
public:
    explicit ThreadPool(size_t workers = 0, size_t maxQueued = 512)
        : maxQueued_(maxQueued == 0 ? 512 : maxQueued) {
        size_t n = workers == 0 ? std::max(1u, std::thread::hardware_concurrency() / 2) : workers;
        for (size_t i = 0; i < n; ++i) threads_.emplace_back([this] { workerLoop(); });
    }
    ~ThreadPool() { stop(); }
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    bool submit(std::function<void()> task) {
        {
            std::lock_guard lock(mutex_);
            if (stopped_ || queue_.size() >= maxQueued_) return false;
            queue_.push(std::move(task));
        }
        cv_.notify_one();
        return true;
    }
    void waitIdle() {
        std::unique_lock lock(mutex_);
        idleCv_.wait(lock, [this] { return queue_.empty() && active_ == 0; });
    }
    void stop() {
        {
            std::lock_guard lock(mutex_);
            if (stopped_) return;
            stopped_ = true;
        }
        cv_.notify_all();
        for (auto& t : threads_) if (t.joinable()) t.join();
        threads_.clear();
    }
    [[nodiscard]] size_t workerCount() const { return threads_.size(); }

private:
    void workerLoop() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stopped_ || !queue_.empty(); });
                if (queue_.empty()) return;
                task = std::move(queue_.front());
                queue_.pop();
                ++active_;
            }
            task();
            {
                std::lock_guard lock(mutex_);
                --active_;
            }
            idleCv_.notify_all();
        }
    }
    std::vector<std::thread> threads_;
    std::queue<std::function<void()>> queue_;
    size_t maxQueued_;
    size_t active_ = 0;
    bool stopped_ = false;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idleCv_;
};

} // namespace obsidian
