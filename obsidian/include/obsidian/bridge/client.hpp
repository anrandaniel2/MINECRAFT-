#pragma once

#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "obsidian/bridge/framing.hpp"

namespace obsidian::bridge {

using Json = nlohmann::json;

std::filesystem::path session_endpoint_path(const std::filesystem::path& socket_directory);
std::filesystem::path control_endpoint_path(const std::filesystem::path& socket_directory);

struct SessionEvent {
  static constexpr std::size_t kPackChunkBytes = 4 * 1024 * 1024;
  std::uint8_t kind = 0;
  Json json;
  std::vector<std::vector<std::uint8_t>> packets;
  std::uint32_t pack_index = 0;
  std::vector<std::uint8_t> data;
  bool terminal = false;
};

class SessionConnection {
 public:
  SessionConnection() = default;
  explicit SessionConnection(std::filesystem::path socket_directory);
  ~SessionConnection();
  SessionConnection(const SessionConnection&) = delete;
  SessionConnection& operator=(const SessionConnection&) = delete;
  SessionConnection(SessionConnection&& other) noexcept;
  SessionConnection& operator=(SessionConnection&& other) noexcept;

  void open(const std::filesystem::path& socket_directory);
  void close();
  bool is_open() const { return fd_ >= 0; }
  void send_connect(const Json& request);
  void send_batch(const std::vector<std::vector<std::uint8_t>>& packets);
  SessionEvent read_event();
  void write_frame(std::span<const std::uint8_t> payload);

 private:
  int fd_ = -1;
  std::filesystem::path socket_directory_;
  std::mutex write_mutex_;
  bool terminal_ = false;
};

class ControlClient {
 public:
  explicit ControlClient(std::filesystem::path socket_directory,
                         std::chrono::milliseconds request_timeout = std::chrono::seconds(2))
      : socket_directory_(std::move(socket_directory)), request_timeout_(request_timeout) {
    if (request_timeout_.count() <= 0) throw BridgeError("control request timeout must be positive");
  }
  // A null params value omits the JSON-RPC member, as required by the Go
  // control server for status/account/events. Pass an object for RPC parameters.
  Json call(const std::string& method, const Json& params = Json());
  Json status() { return call("status.v1"); }
  Json account_status() { return call("account_status.v1"); }
  Json events() { return call("events.v1"); }

 private:
  std::filesystem::path socket_directory_;
  std::chrono::milliseconds request_timeout_;
};

}  // namespace obsidian::bridge
