#include <obsidian/bridge/client.hpp>
#include <obsidian/bridge/contract.hpp>
#include <obsidian/core/json.hpp>
#include <obsidian/core/sha256.hpp>
#include <obsidian/core/wire.hpp>
#include <obsidian/game/simulation.hpp>
#include <obsidian/ui/theme.hpp>
#include <obsidian/world/chunk.hpp>
#include <obsidian/world/meshing.hpp>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

#define REQUIRE(...)                                                                               \
    do {                                                                                           \
        if (!(__VA_ARGS__))                                                                        \
            throw std::runtime_error(std::string("line ") + std::to_string(__LINE__) + ": " +      \
                                     #__VA_ARGS__);                                                \
    } while (false)
int main(int argc, char** argv) {
    try {
        using namespace obsidian;
        if (argc > 1 && std::string(argv[1]) == "--bridge") {
            const auto dir = std::getenv("OBSIDIAN_TEST_SOCKET");
            if (!dir)
                throw std::runtime_error("missing OBSIDIAN_TEST_SOCKET");
            auto status = bridge::Control(dir).status();
            REQUIRE(status.at("schema_version").integer() == 1);
            auto socket = bridge::Socket::connect(dir, true);
            socket.send(bridge::encode_connect(
                            {2259, std::nullopt, std::nullopt, true, core::Json::object()}),
                        bridge::contract::MAX_FRAME_LEN);
            auto frame = socket.receive(bridge::contract::MAX_FRAME_LEN);
            auto handoff = std::get<bridge::Handoff>(bridge::decode_core(frame));
            REQUIRE(handoff.identity.display_name == "Native");
            REQUIRE(handoff.startup.size() == 1);
            frame = socket.receive(bridge::contract::MAX_FRAME_LEN);
            auto pack = std::get<bridge::PackData>(bridge::decode_core(frame));
            REQUIRE(pack.index == 0);
            REQUIRE(pack.data == core::Bytes({97, 98, 99}));
            frame = socket.receive(bridge::contract::MAX_FRAME_LEN);
            auto batch = std::get<bridge::Batch>(bridge::decode_core(frame));
            REQUIRE(batch.packets.size() == 1);
            frame = socket.receive(bridge::contract::MAX_FRAME_LEN);
            auto transfer = std::get<bridge::Transfer>(bridge::decode_core(frame));
            REQUIRE(transfer.port == 19132);
            frame = socket.receive(bridge::contract::MAX_FRAME_LEN);
            auto disconnect = std::get<bridge::Disconnect>(bridge::decode_core(frame));
            REQUIRE(disconnect.reason == 7);
            std::cout << "Go bridge integration passed\n";
            return 0;
        }
        core::Json j = core::Json::parse("{\"a\":1,\"s\":\"hello\",\"nested\":[true,null]}");
        REQUIRE(j.at("a").integer() == 1);
        REQUIRE(j.at("s").string() == "hello");
        REQUIRE(j.at("nested").array_value().size() == 2);
        REQUIRE(j.dump() == "{\"a\":1,\"s\":\"hello\",\"nested\":[true,null]}");
        REQUIRE(core::Json::parse("1.25").real() == 1.25);
        REQUIRE(core::Json::parse("-2.5e2").real() == -250.0);
        auto escaped = core::Json::parse("\"\\uD83D\\uDE00\"");
        REQUIRE(escaped.string() == "😀");
        bool failed = false;
        try {
            (void)core::Json::parse("{\"a\":1,\"a\":2}");
        } catch (const core::JsonError&) {
            failed = true;
        }
        REQUIRE(failed);
        core::Bytes b;
        core::append_varuint(b, 300);
        REQUIRE(b == core::Bytes({0xac, 0x02}));
        REQUIRE(core::varuint(b)->value == 300);
        auto frame = core::frame(b, 64);
        REQUIRE(frame == core::Bytes({0, 0, 0, 2, 0xac, 2}));
        failed = false;
        try {
            (void)core::frame(b, 1);
        } catch (const core::WireError&) {
            failed = true;
        }
        REQUIRE(failed);
        auto sha = core::sha256({});
        REQUIRE(core::hex(sha) ==
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        std::string abc = "abc";
        sha = core::sha256({reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()});
        REQUIRE(core::hex(sha) ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        REQUIRE(core::base64_decode("AAE=") == core::Bytes({0, 1}));
        REQUIRE(bridge::clean_unix_path("/a/../b//c") == "/b/c");
        REQUIRE(bridge::contract::START_GAME_PACKET_ID == 11);
        REQUIRE(bridge::contract::WIRE_PROTOCOL == 2259);
        REQUIRE(bridge::windows_port("127.0.0.1:19132\n") == 19132);
        REQUIRE(!bridge::windows_port("127.0.0.1:019132\n"));
        REQUIRE(!bridge::windows_port("localhost:19132\n"));
        auto batch = bridge::encode_batch({{11, 0}, {12}});
        REQUIRE(batch == core::Bytes({2, 2, 11, 0, 1, 12}));
        REQUIRE(bridge::split_batch({batch.begin() + 1, batch.end()}).size() == 2);
        auto request = bridge::control_request(bridge::contract::METHOD_STATUS);
        REQUIRE(core::Json::parse(core::as_text(request)).at("method").string() == "status.v1");
        auto connected = bridge::encode_connect(
            {2259, 42, {{"raknet", "127.0.0.1:19132"}}, true, core::Json::object()});
        REQUIRE(core::Json::parse(core::as_text({connected.begin() + 1, connected.end()}))
                    .at("target")
                    .at("kind")
                    .string() == "raknet");
        world::World w;
        w.put({0, 0, 0}, 1);
        w.put({1, 0, 0}, 2);
        w.put({-1, -1, -1}, 3);
        REQUIRE(w.at({0, 0, 0}) == 1);
        REQUIRE(w.at({1, 0, 0}) == 2);
        REQUIRE(w.at({-1, -1, -1}) == 3);
        REQUIRE(w.section_count() == 2);
        REQUIRE(world::packed_index(1, 2, 3) == 0x132);
        REQUIRE(world::packed_position(-1, -2) == 0xfffffffffffffffeULL);
        auto mesh = world::mesh_section(w, {0, 0, 0});
        REQUIRE(mesh.vertices.size() == 40);
        REQUIRE(mesh.indices.size() == 60);
        auto v = game::Vec3{1.00000001, 0, 0} + game::Vec3{0.000000001, 0, 0};
        REQUIRE(v.x == 1.0);
        REQUIRE(game::Aabb{{0, 0, 0}, {1, 1, 1}}.intersects({{.5, 0, 0}, {1.5, 1, 1}}));
        REQUIRE(!game::Aabb{{0, 0, 0}, {1, 1, 1}}.intersects({{1, 0, 0}, {2, 1, 1}}));
        REQUIRE(world::palette_words(3) == 410);
        REQUIRE(world::palette_words(5) == 683);
        REQUIRE(world::palette_words(6) == 820);
        REQUIRE(world::palette_words(8) == 1024);
        REQUIRE(world::palette_words(16) == 2048);
        auto palette = world::Palette::decode(3, std::vector<std::uint32_t>(410), {10, 20, 30});
        palette.data[0] = 2;
        REQUIRE(palette.at(0) == 30);
        palette.set(1, 20);
        REQUIRE(palette.at(1) == 20);
        REQUIRE(palette.at(2) == 10);
        palette.set(0, 10);
        REQUIRE(palette.at(0) == 10);
        palette.set(1, 10);
        REQUIRE(palette.values == std::vector<world::Block>({10}));
        REQUIRE(palette.bits == 0);
        std::vector<std::uint32_t> wide(2048);
        wide[0] = 0x00010002;
        auto ids = world::Palette::decode(16, wide, {100, 200, 300});
        REQUIRE(ids.at(0) == 300);
        REQUIRE(ids.at(1) == 200);
        REQUIRE(ids.at(2) == 100);
        ids.set(1, 400);
        REQUIRE(ids.at(1) == 400);
        game::TickClock clock;
        REQUIRE(clock.advance(.02) == 0);
        REQUIRE(clock.advance(.03) == 1);
        REQUIRE(clock.advance(.15) == 3);
        REQUIRE(clock.ticks == 4);
        REQUIRE(std::abs(game::minecraft_sin(0.)) < 1e-6);
        REQUIRE(std::abs(game::minecraft_cos(0.) - 1.) < 1e-6);
        auto direction = game::view_direction(0, 0);
        REQUIRE(std::abs(direction.x) < 1e-6 && std::abs(direction.z - 1.) < 1e-6);
        auto clipped = game::clip({{0, 0, 0}, {1, 1, 1}}, {{1, 0, 0}, {2, 1, 1}}, {2, 0, 0});
        REQUIRE(clipped.x == 0);
        auto overlap = game::clip({{.5, 0, 0}, {1.5, 1, 1}}, {{0, 0, 0}, {1, 1, 1}}, {0, 0, 0});
        REQUIRE(overlap.x == .5);
        auto home = ui::home(1280, 720);
        REQUIRE(!home.texts.empty());
        REQUIRE(ui::hit(home, 10, 10).empty());
        REQUIRE(!home.hits.empty());
        auto compact = ui::home(480, 340);
        REQUIRE(compact.hits.size() == 9);
        REQUIRE(ui::gui_rem(1280, 720) == 10.f);
        REQUIRE(ui::gui_rem(480, 340) == 5.f);
        std::cout << "native regression checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
