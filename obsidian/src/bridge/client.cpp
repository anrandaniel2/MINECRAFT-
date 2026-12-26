#include "obsidian/bridge/client.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstring>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string_view>

#ifndef _WIN32
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace obsidian::bridge {
namespace {

#ifndef _WIN32
constexpr std::size_t kMaxUnixPath = 103;
constexpr std::size_t kLocalSocketBufferBytes = 4 * 1024 * 1024;

std::string clean_unix_path(const std::string& path) {
  const bool rooted = !path.empty() && path.front() == '/';
  std::vector<std::string> components;
  std::size_t offset = 0;
  while (offset <= path.size()) {
    const auto slash = path.find('/', offset);
    const auto end = slash == std::string::npos ? path.size() : slash;
    const auto component = path.substr(offset, end - offset);
    if (!component.empty() && component != ".") {
      if (component == "..") {
        if (!components.empty() && components.back() != "..") components.pop_back();
        else if (!rooted) components.push_back(component);
      } else {
        components.push_back(component);
      }
    }
    if (slash == std::string::npos) break;
    offset = slash + 1;
  }
  std::string result = rooted ? "/" : "";
  for (const auto& component : components) {
    if (!result.empty() && result.back() != '/') result.push_back('/');
    result += component;
  }
  if (result.empty()) result = ".";
  return result;
}

// Small, allocation-free SHA-256 used only for the reference's long Unix endpoint
// fallback. It is not a security boundary; socket ownership is checked separately.
class Sha256 {
 public:
  Sha256() : state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U} {}
  void update(const std::uint8_t* data, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
      block_[block_size_++] = data[i];
      if (block_size_ == 64) { transform(block_.data()); bit_length_ += 512; block_size_ = 0; }
    }
  }
  std::array<std::uint8_t, 32> finish() {
    const std::uint64_t total_bits = bit_length_ + static_cast<std::uint64_t>(block_size_) * 8;
    block_[block_size_++] = 0x80;
    if (block_size_ > 56) {
      while (block_size_ < 64) block_[block_size_++] = 0;
      transform(block_.data());
      block_size_ = 0;
    }
    while (block_size_ < 56) block_[block_size_++] = 0;
    for (int i = 7; i >= 0; --i) block_[block_size_++] = static_cast<std::uint8_t>(total_bits >> (i * 8));
    transform(block_.data());
    std::array<std::uint8_t, 32> result{};
    for (std::size_t i = 0; i < 8; ++i) {
      result[i * 4] = static_cast<std::uint8_t>(state_[i] >> 24);
      result[i * 4 + 1] = static_cast<std::uint8_t>(state_[i] >> 16);
      result[i * 4 + 2] = static_cast<std::uint8_t>(state_[i] >> 8);
      result[i * 4 + 3] = static_cast<std::uint8_t>(state_[i]);
    }
    return result;
  }
 private:
  static std::uint32_t rotate(std::uint32_t value, unsigned amount) { return (value >> amount) | (value << (32 - amount)); }
  void transform(const std::uint8_t* block) {
    static constexpr std::array<std::uint32_t, 64> constants{
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U};
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) {
      words[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                 (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                 (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) | block[i * 4 + 3];
    }
    for (std::size_t i = 16; i < 64; ++i) {
      const auto s0 = rotate(words[i - 15], 7) ^ rotate(words[i - 15], 18) ^ (words[i - 15] >> 3);
      const auto s1 = rotate(words[i - 2], 17) ^ rotate(words[i - 2], 19) ^ (words[i - 2] >> 10);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    auto a=state_[0], b=state_[1], c=state_[2], d=state_[3], e=state_[4], f=state_[5], g=state_[6], h=state_[7];
    for (std::size_t i = 0; i < 64; ++i) {
      const auto s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
      const auto choice = (e & f) ^ (~e & g);
      const auto temp1 = h + s1 + choice + constants[i] + words[i];
      const auto s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
      const auto majority = (a & b) ^ (a & c) ^ (b & c);
      const auto temp2 = s0 + majority;
      h=g; g=f; f=e; e=d+temp1; d=c; c=b; b=a; a=temp1+temp2;
    }
    state_[0]+=a; state_[1]+=b; state_[2]+=c; state_[3]+=d;
    state_[4]+=e; state_[5]+=f; state_[6]+=g; state_[7]+=h;
  }
  std::array<std::uint32_t, 8> state_{};
  std::array<std::uint8_t, 64> block_{};
  std::size_t block_size_ = 0;
  std::uint64_t bit_length_ = 0;
};

std::string sha256_hex(std::string_view input) {
  Sha256 hash;
  hash.update(reinterpret_cast<const std::uint8_t*>(input.data()), input.size());
  const auto digest = hash.finish();
  std::ostringstream output;
  output << std::hex << std::setfill('0');
  for (const auto byte : digest) output << std::setw(2) << static_cast<unsigned>(byte);
  return output.str();
}

std::filesystem::path endpoint_path(const std::filesystem::path& directory, const char* name) {
  if (directory.empty()) throw BridgeError("socket directory is empty");
  const auto joined = clean_unix_path((directory / name).string());
  if (joined.size() <= kMaxUnixPath) return joined;
  return "/tmp/cinnabar-" + sha256_hex(joined).substr(0, 32) + ".sock";
}

void tune_socket_buffer(int fd, int option) {
  int current = 0;
  socklen_t current_size = sizeof(current);
  (void)::getsockopt(fd, SOL_SOCKET, option, &current, &current_size);
  // Match the reference's best-effort tuning: a kernel ceiling below the
  // target is not a connection failure, so try progressively smaller values.
  for (int size = static_cast<int>(kLocalSocketBufferBytes); size > 0 && size > current; size /= 2) {
    if (::setsockopt(fd, SOL_SOCKET, option, &size, sizeof(size)) == 0) return;
  }
}

int open_socket(const std::filesystem::path& path) {
  struct stat metadata {};
  if (lstat(path.c_str(), &metadata) != 0 || !S_ISSOCK(metadata.st_mode) || metadata.st_uid != geteuid())
    throw BridgeError("bridge endpoint is not an owner-checked Unix socket");
  const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) throw BridgeError("could not create bridge socket");
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (path.string().size() >= sizeof(address.sun_path)) { ::close(fd); throw BridgeError("bridge endpoint path is too long"); }
  std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(fd);
    throw BridgeError("could not connect to bridge endpoint");
  }
  tune_socket_buffer(fd, SO_SNDBUF);
  tune_socket_buffer(fd, SO_RCVBUF);
  return fd;
}

using SocketClock = std::chrono::steady_clock;
using SocketDeadline = std::optional<SocketClock::time_point>;

[[noreturn]] void throw_socket_timeout() { throw BridgeError("bridge control request timed out"); }

void wait_until(int fd, short events, const SocketClock::time_point& deadline) {
  while (true) {
    const auto now = SocketClock::now();
    if (now >= deadline) throw_socket_timeout();
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    const int timeout = static_cast<int>(std::min<std::int64_t>(std::max<std::int64_t>(remaining, 1), INT_MAX));
    pollfd ready{fd, events, 0};
    const int result = ::poll(&ready, 1, timeout);
    if (result > 0) return;
    if (result == 0) throw_socket_timeout();
    if (errno != EINTR) throw BridgeError("bridge socket poll failed");
  }
}

void read_exact(int fd, std::uint8_t* destination, std::size_t size,
                const SocketDeadline& deadline = std::nullopt) {
  std::size_t offset = 0;
  while (offset < size) {
    if (deadline) wait_until(fd, POLLIN, *deadline);
    const auto count = ::recv(fd, destination + offset, size - offset, 0);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      if (deadline && (SocketClock::now() >= *deadline ||
          (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))))
        throw_socket_timeout();
      throw BridgeError("bridge connection closed during a frame");
    }
    offset += static_cast<std::size_t>(count);
  }
}

void write_exact(int fd, const std::uint8_t* source, std::size_t size,
                 const SocketDeadline& deadline = std::nullopt) {
  std::size_t offset = 0;
  while (offset < size) {
    if (deadline) wait_until(fd, POLLOUT, *deadline);
    const auto count = ::send(fd, source + offset, size - offset, MSG_NOSIGNAL);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      if (deadline && (SocketClock::now() >= *deadline ||
          (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))))
        throw_socket_timeout();
      throw BridgeError("bridge connection closed during a write");
    }
    offset += static_cast<std::size_t>(count);
  }
}

std::vector<std::uint8_t> read_frame(int fd, std::size_t maximum,
                                     const SocketDeadline& deadline = std::nullopt) {
  std::array<std::uint8_t, 4> header{};
  read_exact(fd, header.data(), header.size(), deadline);
  const std::uint32_t length = (static_cast<std::uint32_t>(header[0]) << 24) |
                               (static_cast<std::uint32_t>(header[1]) << 16) |
                               (static_cast<std::uint32_t>(header[2]) << 8) | header[3];
  if (length == 0 || length > maximum) throw BridgeError("invalid bridge frame length");
  std::vector<std::uint8_t> payload(length);
  read_exact(fd, payload.data(), payload.size(), deadline);
  return payload;
}

Json parse_json(const std::vector<std::uint8_t>& bytes) {
  try { return Json::parse(bytes.begin(), bytes.end()); }
  catch (const std::exception&) { throw BridgeError("invalid JSON in bridge message"); }
}
#endif

}  // namespace

std::filesystem::path session_endpoint_path(const std::filesystem::path& socket_directory) {
#ifndef _WIN32
  return endpoint_path(socket_directory, "session.sock");
#else
  if (socket_directory.empty()) throw BridgeError("socket directory is empty");
  return socket_directory / "session.addr";
#endif
}

std::filesystem::path control_endpoint_path(const std::filesystem::path& socket_directory) {
#ifndef _WIN32
  return endpoint_path(socket_directory, "control.sock");
#else
  if (socket_directory.empty()) throw BridgeError("socket directory is empty");
  return socket_directory / "control.addr";
#endif
}

SessionConnection::SessionConnection(std::filesystem::path socket_directory) { open(std::move(socket_directory)); }
SessionConnection::~SessionConnection() { close(); }

SessionConnection::SessionConnection(SessionConnection&& other) noexcept {
  std::lock_guard lock(other.write_mutex_);
  fd_ = other.fd_; other.fd_ = -1;
  socket_directory_ = std::move(other.socket_directory_);
  terminal_ = other.terminal_;
}

SessionConnection& SessionConnection::operator=(SessionConnection&& other) noexcept {
  if (this == &other) return *this;
  close();
  std::scoped_lock lock(write_mutex_, other.write_mutex_);
  fd_ = other.fd_; other.fd_ = -1;
  socket_directory_ = std::move(other.socket_directory_);
  terminal_ = other.terminal_;
  return *this;
}

void SessionConnection::open(const std::filesystem::path& socket_directory) {
  close();
#ifndef _WIN32
  fd_ = open_socket(session_endpoint_path(socket_directory));
  socket_directory_ = socket_directory;
  terminal_ = false;
#else
  (void)socket_directory;
  throw BridgeError("Windows bridge transport requires the TCP publication adapter");
#endif
}

void SessionConnection::close() {
  std::lock_guard lock(write_mutex_);
#ifndef _WIN32
  if (fd_ >= 0) ::close(fd_);
#endif
  fd_ = -1;
  terminal_ = false;
}

void SessionConnection::write_frame(std::span<const std::uint8_t> payload) {
  if (terminal_) throw BridgeError("session is terminal");
  const auto encoded = encode_frame(payload, kMaxFrameLength);
  std::lock_guard lock(write_mutex_);
#ifndef _WIN32
  if (fd_ < 0) throw BridgeError("session is not open");
  write_exact(fd_, encoded.data(), encoded.size());
#else
  (void)encoded;
  throw BridgeError("Windows bridge transport is unavailable");
#endif
}

void SessionConnection::send_connect(const Json& request) {
  if (!request.is_object() || !request.contains("client_data")) throw BridgeError("connect requires client_data");
  const auto body = request.dump();
  std::vector<std::uint8_t> payload;
  payload.reserve(body.size() + 1);
  payload.push_back(kSessionConnect);
  payload.insert(payload.end(), body.begin(), body.end());
  write_frame(payload);
}

void SessionConnection::send_batch(const std::vector<std::vector<std::uint8_t>>& packets) {
  const auto body = encode_batch(packets);
  std::vector<std::uint8_t> payload;
  payload.reserve(body.size() + 1);
  payload.push_back(kSessionBatch);
  payload.insert(payload.end(), body.begin(), body.end());
  write_frame(payload);
}

SessionEvent SessionConnection::read_event() {
  if (terminal_) throw BridgeError("session already terminated");
#ifndef _WIN32
  if (fd_ < 0) throw BridgeError("session is not open");
  auto payload = read_frame(fd_, kMaxFrameLength);
  if (payload.empty()) throw BridgeError("empty session frame");
  SessionEvent event;
  event.kind = payload[0];
  const std::span<const std::uint8_t> body(payload.data() + 1, payload.size() - 1);
  switch (event.kind) {
    case kSessionBatch:
      event.packets = decode_batch(body);
      break;
    case kSessionHandoff: {
      if (body.size() < 4) throw BridgeError("truncated handoff");
      const std::uint32_t metadata_size = (static_cast<std::uint32_t>(body[0]) << 24) |
          (static_cast<std::uint32_t>(body[1]) << 16) | (static_cast<std::uint32_t>(body[2]) << 8) | body[3];
      if (metadata_size == 0 || metadata_size > body.size() - 4) throw BridgeError("invalid handoff metadata length");
      const std::vector<std::uint8_t> metadata(body.begin() + 4, body.begin() + 4 + metadata_size);
      event.json = parse_json(metadata);
      const auto startup = body.subspan(4 + metadata_size);
      if (!startup.empty()) event.packets = decode_batch(startup);
      break;
    }
    case kSessionPackData:
      if (body.size() < 4) throw BridgeError("truncated pack frame");
      event.pack_index = (static_cast<std::uint32_t>(body[0]) << 24) |
          (static_cast<std::uint32_t>(body[1]) << 16) | (static_cast<std::uint32_t>(body[2]) << 8) | body[3];
      event.data.assign(body.begin() + 4, body.end());
      if (event.data.empty() || event.data.size() > SessionEvent::kPackChunkBytes)
        throw BridgeError("invalid resource-pack chunk length");
      break;
    case kSessionTransfer:
    case kSessionDisconnect:
      event.json = parse_json(std::vector<std::uint8_t>(body.begin(), body.end()));
      event.terminal = true;
      terminal_ = true;
      break;
    default:
      throw BridgeError("unknown session frame kind");
  }
  return event;
#else
  (void)terminal_;
  throw BridgeError("Windows bridge transport is unavailable");
#endif
}

Json ControlClient::call(const std::string& method, const Json& params) {
#ifndef _WIN32
  int fd = open_socket(control_endpoint_path(socket_directory_));
  try {
    if (method.empty()) throw BridgeError("control RPC method is empty");
    Json request{{"jsonrpc", "2.0"}, {"id", 1}, {"method", method}};
    if (!params.is_null()) request["params"] = params;
    const auto body = request.dump();
    std::vector<std::uint8_t> payload(body.begin(), body.end());
    const auto encoded = encode_frame(payload, kMaxControlFrameLength);
    const auto write_deadline = SocketClock::now() + request_timeout_;
    write_exact(fd, encoded.data(), encoded.size(), write_deadline);
    const auto read_deadline = SocketClock::now() + request_timeout_;
    const auto response_bytes = read_frame(fd, kMaxControlFrameLength, read_deadline);
    ::close(fd);
    fd = -1;
    const auto response = parse_json(response_bytes);
    if (!response.is_object() || response.value("jsonrpc", "") != "2.0" || response.value("id", 0) != 1)
      throw BridgeError("invalid control response envelope");
    const bool has_result = response.contains("result") && !response["result"].is_null();
    const bool has_error = response.contains("error") && !response["error"].is_null();
    if (has_result == has_error) throw BridgeError("invalid control response body");
    if (has_error) {
      const int code = response["error"].value("code", 0);
      throw BridgeError("control RPC failed with code " + std::to_string(code));
    }
    const auto& result = response["result"];
    if (!result.is_object() || result.value("schema_version", 0) != 1)
      throw BridgeError("unsupported control schema version");
    return result;
  } catch (...) {
    if (fd >= 0) ::close(fd);
    throw;
  }
#else
  (void)method; (void)params;
  throw BridgeError("Windows bridge transport is unavailable");
#endif
}

}  // namespace obsidian::bridge
