#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <obsidian/core/json.hpp>
#include <obsidian/core/wire.hpp>

namespace obsidian::bridge {

inline constexpr std::uint64_t kRequestId = 1;

struct ConnectRequest {
    std::int32_t protocol{};
    std::optional<std::uint64_t> join_profile_id;
    std::optional<std::pair<std::string, std::string>> target;
    bool client_cache{};
    core::Json client_data = core::Json::object();
};

struct Identity {
    std::string display_name, xuid, uuid;
};
struct Pack {
    std::string uuid, version, sub_pack, content_key, cache_path;
    std::uint64_t size{};
    std::optional<std::array<std::uint8_t, 32>> sha256, cache_sha256;
};
struct Handoff {
    Identity identity;
    bool client_cache{}, packs_required{};
    std::uint64_t pack_stream{}, trace_conn{};
    std::vector<Pack> packs;
    std::vector<core::Bytes> startup;
};
struct Transfer {
    std::string address;
    std::uint16_t port{};
    bool reload_world{};
};
struct Disconnect {
    std::int32_t reason{};
    std::string message, filtered_message;
    bool hide_screen{};
};
struct PackData {
    std::uint32_t index{};
    core::Bytes data;
};
struct Batch {
    std::vector<core::Bytes> packets;
};
using Message = std::variant<Handoff, PackData, Batch, Transfer, Disconnect>;

[[nodiscard]] std::filesystem::path endpoint(const std::filesystem::path& directory, bool session);
[[nodiscard]] std::string clean_unix_path(std::string_view path);
[[nodiscard]] std::optional<std::uint16_t> windows_port(std::string_view publication);
[[nodiscard]] core::Bytes encode_connect(const ConnectRequest& request);
[[nodiscard]] core::Bytes encode_batch(const std::vector<core::Bytes>& packets);
[[nodiscard]] std::vector<core::Bytes> split_batch(std::span<const std::uint8_t> body);
[[nodiscard]] Message decode_core(std::span<const std::uint8_t> frame);
[[nodiscard]] core::Bytes control_request(std::string_view method,
                                          const core::Json* params = nullptr,
                                          std::uint64_t id = kRequestId);

class Socket {
  public:
    Socket() = default;
    ~Socket();
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;
    static Socket connect(const std::filesystem::path& directory, bool session);
    void send(std::span<const std::uint8_t> frame, std::size_t maximum);
    [[nodiscard]] core::Bytes receive(std::size_t maximum);
    [[nodiscard]] std::optional<core::Bytes> poll(std::size_t maximum,
                                                  std::chrono::milliseconds timeout);
    void close();

  private:
    explicit Socket(std::intptr_t fd) : fd_(fd) {}
    std::intptr_t fd_{-1};
};

class Control {
  public:
    explicit Control(std::filesystem::path directory) : directory_(std::move(directory)) {}
    [[nodiscard]] core::Json call(std::string_view method,
                                  const core::Json* params = nullptr) const;
    [[nodiscard]] core::Json status() const;

  private:
    std::filesystem::path directory_;
};

} // namespace obsidian::bridge
