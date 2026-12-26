// Work-stealing thread pool shared by chunk decoding, meshing, lighting and asset uploads.
//
// Mobile constraints drive the design:
//   * One pool for the whole process. Spawning a pool per subsystem oversubscribes a 4-8 core
//     phone and adds wake-up latency the scheduler cannot see.
//   * Two priorities. Latency-critical work (the column in front of the camera, GPU uploads)
//     must not queue behind bulk light propagation, so each worker checks the high-priority
//     queue first.
//   * Explicit `wait_idle`/`drain` for deterministic tests and for the streaming seam, so no
//     test ever sleeps to wait for workers.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace obsidian::base {

enum class TaskPriority : int { High = 0, Normal = 1 };

class ThreadPool {
public:
    using Task = std::function<void()>;

    // `worker_count` 0 selects a hardware-derived default: half the logical cores, clamped to
    // [2, 6]. Phones share L3 and memory bandwidth between CPU clusters, so saturating every
    // core with streaming work raises frame-time variance instead of lowering it.
    explicit ThreadPool(std::size_t worker_count = 0, std::string name = "obsidian-pool");
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

    // Queues a task. Never blocks and never runs the task inline, even when called from a
    // worker: inline execution would break the priority guarantee.
    void submit(Task task, TaskPriority priority = TaskPriority::Normal);

    // Runs `fn(index)` for every index in [0, count) and returns once all invocations finish.
    // When called from a worker the caller participates, so nested parallelism cannot deadlock.
    void parallel_for(std::size_t count, const std::function<void(std::size_t)>& fn);

    // Blocks until every queued task has finished. Safe to call from the main thread only.
    void wait_idle();

    // Stops accepting work, drops queued tasks and joins workers. Called by the destructor.
    void shutdown();

    [[nodiscard]] std::size_t worker_count() const noexcept { return workers_.size(); }
    [[nodiscard]] std::size_t pending_tasks() const noexcept;
    [[nodiscard]] static std::size_t default_worker_count() noexcept;

private:
    struct Queue {
        std::mutex mutex;
        std::deque<Task> high;
        std::deque<Task> normal;

        [[nodiscard]] bool empty() const noexcept { return high.empty() && normal.empty(); }
        [[nodiscard]] std::size_t size() const noexcept { return high.size() + normal.size(); }
    };

    void worker_main(std::size_t index);
    [[nodiscard]] bool try_run_one(std::size_t index);
    void finish_task();

    std::vector<std::unique_ptr<Queue>> queues_;
    std::vector<std::thread> workers_;
    std::atomic<std::size_t> pending_{0};
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint32_t> round_robin_{0};
    std::mutex idle_mutex_;
    std::condition_variable idle_cv_;
    std::string name_;
};

}  // namespace obsidian::base
