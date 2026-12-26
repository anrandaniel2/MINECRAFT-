#include "tests.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "obsidian/bridge/client.hpp"
#include "obsidian/bridge/framing.hpp"

namespace obsidian::tests {
namespace {
using namespace obsidian::bridge;

void test_framing() {
  const std::vector<std::uint8_t> first{1, 2, 3, 4};
  const std::vector<std::uint8_t> second{9, 8};
  const auto a = encode_frame(first);
  const auto b = encode_frame(second);
  std::vector<std::uint8_t> stream = a;
  stream.insert(stream.end(), b.begin(), b.end());
  FrameDecoder decoder;
  std::vector<std::vector<std::uint8_t>> frames;
  for (const auto byte : stream) {
    const std::array<std::uint8_t, 1> fragment{byte};
    decoder.consume(fragment, frames);
  }
  decoder.finish();
  OBSIDIAN_CHECK(frames.size() == 2);
  OBSIDIAN_CHECK(frames[0] == first && frames[1] == second);

  FrameDecoder bounded(4);
  frames.clear();
  const std::array<std::uint8_t, 5> too_large{0, 0, 0, 5, 0};
  bool threw = false;
  try { bounded.consume(too_large, frames); } catch (const BridgeError&) { threw = true; }
  OBSIDIAN_CHECK(threw);
  OBSIDIAN_CHECK_THROWS(encode_frame(std::span<const std::uint8_t>{}));

  FrameDecoder truncated;
  frames.clear();
  truncated.consume(std::span<const std::uint8_t>(a.data(), 3), frames);
  OBSIDIAN_CHECK_THROWS(truncated.finish());
}

void test_varuint_and_batch() {
  for (const std::uint32_t value : {0U, 1U, 127U, 128U, 16384U, 0xffffffffU}) {
    const auto encoded = encode_varuint32(value);
    const auto [decoded, used] = decode_varuint32(encoded);
    OBSIDIAN_CHECK(decoded == value && used == encoded.size());
  }
  const std::vector<std::vector<std::uint8_t>> packets{{1, 2, 3}, {4, 5}};
  const auto body = encode_batch(packets);
  const auto decoded = decode_batch(body);
  OBSIDIAN_CHECK(decoded == packets);
  OBSIDIAN_CHECK_THROWS(encode_batch({}));
  OBSIDIAN_CHECK_THROWS(decode_batch({}));
  auto bad = body;
  bad[0] = 20;
  OBSIDIAN_CHECK_THROWS(decode_batch(bad));
}

}  // namespace

#ifndef _WIN32
class TestUnixSocket {
 public:
  explicit TestUnixSocket(const std::string& name)
      : directory_(std::filesystem::temp_directory_path() /
                   ("obsidian-bridge-test-" + std::to_string(::getpid()))) {
    std::filesystem::create_directories(directory_);
    path_ = directory_ / name;
    std::filesystem::remove(path_);
    listener_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener_ < 0) throw std::runtime_error("socket creation failed");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path_.string().size() >= sizeof(address.sun_path)) throw std::runtime_error("socket path too long");
    std::strncpy(address.sun_path, path_.c_str(), sizeof(address.sun_path) - 1);
    if (::bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(listener_, 1) != 0) throw std::runtime_error("socket bind failed");
  }
  ~TestUnixSocket() {
    if (listener_ >= 0) ::close(listener_);
    std::error_code error;
    std::filesystem::remove(path_, error);
    std::filesystem::remove(directory_, error);
  }
  const std::filesystem::path& directory() const { return directory_; }
  int accept() {
    pollfd ready{listener_, POLLIN, 0};
    if (::poll(&ready, 1, 2000) <= 0) throw std::runtime_error("socket accept timed out");
    const int client = ::accept(listener_, nullptr, nullptr);
    if (client < 0) throw std::runtime_error("socket accept failed");
    return client;
  }
 private:
  int listener_ = -1;
  std::filesystem::path directory_;
  std::filesystem::path path_;
};

void write_all(int fd, const std::uint8_t* data, std::size_t size) {
  std::size_t offset = 0;
  while (offset < size) {
    const auto count = ::send(fd, data + offset, size - offset, MSG_NOSIGNAL);
    if (count <= 0) throw std::runtime_error("socket write failed");
    offset += static_cast<std::size_t>(count);
  }
}

std::vector<std::uint8_t> read_all_frame(int fd) {
  std::array<std::uint8_t, 4> header{};
  std::size_t offset = 0;
  while (offset < header.size()) {
    const auto count = ::recv(fd, header.data() + offset, header.size() - offset, 0);
    if (count <= 0) throw std::runtime_error("socket read failed");
    offset += static_cast<std::size_t>(count);
  }
  const std::uint32_t length = (static_cast<std::uint32_t>(header[0]) << 24) |
      (static_cast<std::uint32_t>(header[1]) << 16) | (static_cast<std::uint32_t>(header[2]) << 8) | header[3];
  if (length == 0 || length > kMaxFrameLength) throw std::runtime_error("bad test frame");
  std::vector<std::uint8_t> result(length);
  offset = 0;
  while (offset < result.size()) {
    const auto count = ::recv(fd, result.data() + offset, result.size() - offset, 0);
    if (count <= 0) throw std::runtime_error("socket payload read failed");
    offset += static_cast<std::size_t>(count);
  }
  return result;
}

void send_test_frame(int fd, const std::vector<std::uint8_t>& payload) {
  const auto framed = encode_frame(payload);
  write_all(fd, framed.data(), framed.size());
}

void test_unix_rpc_and_session() {
  {
    TestUnixSocket server("control.sock");
    bool had_params = true;
    std::exception_ptr server_error;
    std::thread worker([&] {
      try {
        const int fd = server.accept();
        const auto bytes = read_all_frame(fd);
        const auto request = Json::parse(bytes.begin(), bytes.end());
        had_params = request.contains("params");
        const std::string response = R"({"jsonrpc":"2.0","id":1,"result":{"schema_version":1,"ok":true}})";
        send_test_frame(fd, std::vector<std::uint8_t>(response.begin(), response.end()));
        ::close(fd);
      } catch (...) { server_error = std::current_exception(); }
    });
    std::exception_ptr client_error;
    Json result;
    try { result = ControlClient(server.directory()).status(); } catch (...) { client_error = std::current_exception(); }
    worker.join();
    OBSIDIAN_CHECK(!server_error && !client_error);
    OBSIDIAN_CHECK(!had_params);
    OBSIDIAN_CHECK(result.value("schema_version", 0) == 1 && result.value("ok", false));
  }
  {
    TestUnixSocket server("control.sock");
    std::exception_ptr server_error;
    std::thread worker([&] {
      try {
        const int fd = server.accept();
        (void)read_all_frame(fd);
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        ::close(fd);
      } catch (...) { server_error = std::current_exception(); }
    });
    bool timed_out = false;
    try {
      (void)ControlClient(server.directory(), std::chrono::milliseconds(20)).status();
    } catch (const BridgeError& error) {
      timed_out = std::string(error.what()).find("timed out") != std::string::npos;
    } catch (...) {
      // The common check below reports the unexpected exception.
    }
    worker.join();
    OBSIDIAN_CHECK(!server_error && timed_out);
  }
  {
    TestUnixSocket server("session.sock");
    std::exception_ptr server_error;
    std::thread worker([&] {
      try {
        const int fd = server.accept();
        const auto connect = read_all_frame(fd);
        OBSIDIAN_CHECK(connect.size() > 1 && connect[0] == kSessionConnect);
        const auto request = Json::parse(connect.begin() + 1, connect.end());
        OBSIDIAN_CHECK(request.contains("client_data"));
        const std::string metadata = R"({"identity":{"display_name":"Steve"}})";
        std::vector<std::uint8_t> handoff{kSessionHandoff,
            static_cast<std::uint8_t>(metadata.size() >> 24), static_cast<std::uint8_t>(metadata.size() >> 16),
            static_cast<std::uint8_t>(metadata.size() >> 8), static_cast<std::uint8_t>(metadata.size())};
        handoff.insert(handoff.end(), metadata.begin(), metadata.end());
        const std::vector<std::uint8_t> packet{1, 2, 3};
        const auto length = encode_varuint32(packet.size());
        handoff.insert(handoff.end(), length.begin(), length.end());
        handoff.insert(handoff.end(), packet.begin(), packet.end());
        send_test_frame(fd, handoff);
        std::vector<std::uint8_t> pack{kSessionPackData, 0, 0, 0, 2, 9, 8};
        send_test_frame(fd, pack);
        std::vector<std::uint8_t> oversized{kSessionPackData, 0, 0, 0, 0};
        const std::uint32_t chunk_length = 4 * 1024 * 1024 + 1;
        oversized[1] = static_cast<std::uint8_t>(chunk_length >> 24);
        oversized[2] = static_cast<std::uint8_t>(chunk_length >> 16);
        oversized[3] = static_cast<std::uint8_t>(chunk_length >> 8);
        oversized[4] = static_cast<std::uint8_t>(chunk_length);
        oversized.insert(oversized.end(), chunk_length, 0);
        send_test_frame(fd, oversized);
        const std::string disconnect = R"({"reason":1,"message":"done"})";
        std::vector<std::uint8_t> terminal{kSessionDisconnect};
        terminal.insert(terminal.end(), disconnect.begin(), disconnect.end());
        send_test_frame(fd, terminal);
        ::close(fd);
      } catch (...) { server_error = std::current_exception(); }
    });
    std::exception_ptr client_error;
    try {
      SessionConnection connection(server.directory());
      connection.send_connect(Json{{"protocol", 1}, {"client_data", Json::object()}});
      const auto handoff = connection.read_event();
      OBSIDIAN_CHECK(handoff.kind == kSessionHandoff && handoff.packets.size() == 1);
      OBSIDIAN_CHECK(handoff.json["identity"]["display_name"] == "Steve");
      const auto pack = connection.read_event();
      OBSIDIAN_CHECK(pack.kind == kSessionPackData && pack.pack_index == 2 && pack.data == std::vector<std::uint8_t>({9, 8}));
      bool rejected_oversized = false;
      try { connection.read_event(); } catch (const BridgeError&) { rejected_oversized = true; }
      OBSIDIAN_CHECK(rejected_oversized);
      const auto terminal = connection.read_event();
      OBSIDIAN_CHECK(terminal.kind == kSessionDisconnect && terminal.terminal);
    } catch (...) { client_error = std::current_exception(); }
    worker.join();
    OBSIDIAN_CHECK(!server_error && !client_error);
  }
}
#endif

void test_endpoints() {
  OBSIDIAN_CHECK(session_endpoint_path("/tmp//alpha/./beta/../gamma") ==
                 std::filesystem::path("/tmp/alpha/gamma/session.sock"));
  const std::string exact_limit = "/" + std::string(89, 'a');
  OBSIDIAN_CHECK(session_endpoint_path(exact_limit) ==
                 std::filesystem::path(exact_limit + "/session.sock"));
  const std::string long_directory = "/" + std::string(90, 'a');
  OBSIDIAN_CHECK(session_endpoint_path(long_directory) ==
                 std::filesystem::path("/tmp/cinnabar-7fd044d8c1267c6c811743235894f173.sock"));
  std::string repeated_parent = "/tmp/";
  for (int i = 0; i < 12; ++i) repeated_parent += "segment/../";
  OBSIDIAN_CHECK(session_endpoint_path(repeated_parent) == std::filesystem::path("/tmp/session.sock"));
  std::string unicode = "/tmp/";
  for (int i = 0; i < 20; ++i) unicode += "路径/";
  OBSIDIAN_CHECK(session_endpoint_path(unicode) ==
                 std::filesystem::path("/tmp/cinnabar-5c1dfe1714387b77a31b244a7b24f395.sock"));
  std::string non_utf8 = std::string("/tmp/\xff/") + std::string(100, 'x');
  OBSIDIAN_CHECK(session_endpoint_path(non_utf8) ==
                 std::filesystem::path("/tmp/cinnabar-823775e4bae38410a0353858827b2a30.sock"));
}

void run_bridge_tests() {
  test_framing();
  test_varuint_and_batch();
  test_endpoints();
#ifndef _WIN32
  test_unix_rpc_and_session();
#endif
}

}  // namespace obsidian::tests
