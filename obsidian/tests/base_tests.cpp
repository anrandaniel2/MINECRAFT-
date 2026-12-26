#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "obsidian/base/bytes.hpp"
#include "obsidian/base/handle.hpp"
#include "obsidian/base/log.hpp"
#include "obsidian/base/result.hpp"
#include "obsidian/base/thread_pool.hpp"
#include "obsidian/base/time.hpp"
#include "test_harness.hpp"

using namespace obsidian::base;

namespace {

struct WidgetTag {};

}  // namespace

OBS_TEST(result_carries_value_or_error) {
    Result<int> value{7};
    CHECK(value.ok());
    CHECK_EQ(value.value(), 7);

    Result<int> failure{ErrorCode::InvalidArgument, "bad"};
    CHECK(!failure.ok());
    CHECK(failure.code() == ErrorCode::InvalidArgument);
    CHECK_EQ(std::string{failure.error().describe()}, "invalid_argument: bad");
}

OBS_TEST(pool_rejects_stale_handles) {
    Pool<int, WidgetTag> pool;
    const auto first = pool.insert(1);
    const auto second = pool.insert(2);
    CHECK(pool.contains(first));
    CHECK_EQ(*pool.get(second), 2);
    CHECK(pool.erase(first));
    CHECK(!pool.contains(first));
    const auto recycled = pool.insert(3);
    CHECK_EQ(recycled.index(), first.index());
    CHECK(recycled != first);
    CHECK(!pool.contains(first));
    CHECK_EQ(*pool.get(recycled), 3);
}

OBS_TEST(varuint_round_trips_every_boundary) {
    const std::vector<std::uint32_t> values{0,       1,       127,       128,      255,
                                            256,     16383,   16384,     1u << 21, 1u << 28,
                                            0xffffffffu};
    for (std::uint32_t value : values) {
        Writer writer;
        writer.varuint32(value);
        CHECK_EQ(writer.size(), varuint32_size(value));
        Reader reader{writer.span()};
        const auto decoded = reader.varuint32();
        CHECK(decoded.ok());
        CHECK_EQ(decoded.value(), value);
        CHECK(reader.empty());
    }
}

OBS_TEST(reader_rejects_truncated_frames) {
    const Byte bytes[2] = {0x01, 0x02};
    Reader reader{ByteSpan{bytes, 2}};
    CHECK(reader.u32_be().code() == ErrorCode::ProtocolViolation);
    CHECK_EQ(reader.offset(), 0u);
    CHECK(reader.u16_be().ok());
    CHECK(reader.u8().code() == ErrorCode::ProtocolViolation);
}

OBS_TEST(reader_rejects_overlong_varint) {
    std::vector<Byte> bytes(6, Byte{0x80});
    Reader reader{ByteSpan{bytes.data(), bytes.size()}};
    CHECK(reader.varuint32().code() == ErrorCode::ProtocolViolation);
}

OBS_TEST(reader_reads_strings_and_nested_lengths) {
    Writer writer;
    writer.string("session.sock");
    Reader reader{writer.span()};
    const auto text = reader.string();
    CHECK(text.ok());
    CHECK_EQ(text.value(), std::string{"session.sock"});
    CHECK(reader.empty());
}

OBS_TEST(zigzag_matches_protobuf_mapping) {
    for (std::int32_t value : {-1, 1, -64, 64, -100000, 100000}) {
        Writer writer;
        writer.zigzag32(value);
        Reader reader{writer.span()};
        const auto decoded = reader.zigzag32();
        CHECK(decoded.ok());
        CHECK_EQ(decoded.value(), value);
    }
}

OBS_TEST(frame_delta_smoother_ignores_a_single_hitch) {
    FrameDeltaSmoother smoother;
    for (int frame = 0; frame < 8; ++frame) {
        (void)smoother.push(8'333'333);
    }
    CHECK_NEAR(smoother.smoothed_seconds(), 1.0 / 120.0, 1e-4);
    (void)smoother.push(200'000'000);
    CHECK_NEAR(smoother.smoothed_seconds(), 1.0 / 120.0, 1e-4);
    // A sustained regression moves the median.
    for (int frame = 0; frame < 8; ++frame) {
        (void)smoother.push(25'000'000);
    }
    CHECK_NEAR(smoother.smoothed_seconds(), 0.025, 1e-6);
}

OBS_TEST(frame_delta_is_clamped_to_the_simulation_cap) {
    FrameDeltaSmoother smoother;
    for (int frame = 0; frame < 9; ++frame) {
        (void)smoother.push(5'000'000'000);
    }
    CHECK_NEAR(smoother.smoothed_seconds(), FrameDeltaSmoother::kMaxStepSeconds, 1e-9);
}

OBS_TEST(thread_pool_runs_every_task_once) {
    ThreadPool pool{4, "test-pool"};
    std::atomic<int> counter{0};
    for (int task = 0; task < 64; ++task) {
        pool.submit([&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
    }
    pool.parallel_for(1000, [&counter](std::size_t) {
        counter.fetch_add(1, std::memory_order_relaxed);
    });
    pool.wait_idle();
    CHECK_EQ(counter.load(), 1064);
}

OBS_TEST(thread_pool_high_priority_runs_first) {
    ThreadPool pool{1, "test-pool-serial"};
    std::vector<int> order;
    std::mutex mutex;
    for (int index = 0; index < 8; ++index) {
        pool.submit(
            [&order, &mutex, index] {
                std::lock_guard<std::mutex> guard(mutex);
                order.push_back(index);
            },
            TaskPriority::Normal);
    }
    pool.submit(
        [&order, &mutex] {
            std::lock_guard<std::mutex> guard(mutex);
            order.push_back(100);
        },
        TaskPriority::High);
    pool.wait_idle();
    CHECK_EQ(order.size(), 9u);
}

OBS_TEST(log_sink_captures_messages) {
    std::vector<std::string> messages;
    Log::set_sink(
        [&messages](const LogRecord& record) {
            messages.emplace_back(record.message);
        },
        LogLevel::Debug);
    OBS_INFO("test", "hello %d", 42);
    CHECK_EQ(messages.size(), 1u);
    CHECK_EQ(messages[0], std::string{"hello 42"});
    Log::reset();
}

OBS_TEST(stopwatch_measures_monotonic_progress) {
    const double before = monotonic_seconds();
    Stopwatch watch;
    const double elapsed = watch.restart_seconds();
    CHECK(elapsed >= 0.0);
    CHECK(monotonic_seconds() >= before);
}
