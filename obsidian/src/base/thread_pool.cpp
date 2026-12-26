#include "obsidian/base/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

#include "obsidian/base/log.hpp"

namespace obsidian::base {

std::size_t ThreadPool::default_worker_count() noexcept {
    const unsigned hardware = std::thread::hardware_concurrency();
    if (hardware == 0) {
        return 2;
    }
    std::size_t workers = hardware / 2;
    workers = std::clamp<std::size_t>(workers, 2, 6);
    return workers;
}

ThreadPool::ThreadPool(std::size_t worker_count, std::string name) : name_(std::move(name)) {
    const std::size_t count = worker_count == 0 ? default_worker_count() : worker_count;
    queues_.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        queues_.push_back(std::make_unique<Queue>());
    }
    workers_.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        workers_.emplace_back([this, index] { worker_main(index); });
    }
    OBS_DEBUG("threadpool", "%s started with %zu workers", name_.c_str(), count);
}

ThreadPool::~ThreadPool() { shutdown(); }

void ThreadPool::submit(Task task, TaskPriority priority) {
    if (!task || stopping_.load(std::memory_order_acquire)) {
        return;
    }
    // Round-robin placement keeps short tasks from piling onto one worker; a worker that finds
    // its own queue empty steals, so imbalance stays bounded.
    const std::size_t index =
        static_cast<std::size_t>(round_robin_.fetch_add(1, std::memory_order_relaxed)) %
        queues_.size();
    Queue& queue = *queues_[index];
    {
        std::lock_guard<std::mutex> guard(queue.mutex);
        if (priority == TaskPriority::High) {
            queue.high.push_back(std::move(task));
        } else {
            queue.normal.push_back(std::move(task));
        }
    }
    pending_.fetch_add(1, std::memory_order_acq_rel);
    // A waiting worker wakes, takes the task, and returns to the condition variable.
    idle_cv_.notify_one();
}

bool ThreadPool::try_run_one(std::size_t index) {
    Task task;
    {
        Queue& local = *queues_[index];
        std::lock_guard<std::mutex> guard(local.mutex);
        if (!local.high.empty()) {
            task = std::move(local.high.front());
            local.high.pop_front();
        } else if (!local.normal.empty()) {
            task = std::move(local.normal.front());
            local.normal.pop_front();
        }
    }
    if (!task) {
        for (std::size_t offset = 1; offset < queues_.size(); ++offset) {
            Queue& other = *queues_[(index + offset) % queues_.size()];
            std::lock_guard<std::mutex> guard(other.mutex);
            if (!other.high.empty()) {
                task = std::move(other.high.back());
                other.high.pop_back();
                break;
            }
            if (!other.normal.empty()) {
                task = std::move(other.normal.back());
                other.normal.pop_back();
                break;
            }
        }
    }
    if (!task) {
        return false;
    }
    task();
    finish_task();
    return true;
}

void ThreadPool::finish_task() {
    if (pending_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        std::lock_guard<std::mutex> guard(idle_mutex_);
        idle_cv_.notify_all();
    }
}

void ThreadPool::worker_main(std::size_t index) {
    while (!stopping_.load(std::memory_order_acquire)) {
        if (try_run_one(index)) {
            continue;
        }
        std::unique_lock<std::mutex> lock(idle_mutex_);
        idle_cv_.wait_for(lock, std::chrono::milliseconds(2), [this] {
            return stopping_.load(std::memory_order_acquire) ||
                   pending_.load(std::memory_order_acquire) != 0;
        });
    }
}

void ThreadPool::parallel_for(std::size_t count, const std::function<void(std::size_t)>& fn) {
    if (count == 0) {
        return;
    }
    if (count == 1 || workers_.empty()) {
        for (std::size_t index = 0; index < count; ++index) {
            fn(index);
        }
        return;
    }
    // Fan out all but the last item, run the last one on the calling thread, then wait for the
    // fan-out. Scaling the fan-out by the worker count keeps short ranges from paying an
    // atomic rendezvous per item.
    std::atomic<std::size_t> remaining{0};
    std::mutex done_mutex;
    std::condition_variable done_cv;
    const std::size_t fan_out = std::min(count, workers_.size() * 4);
    remaining.store(fan_out, std::memory_order_release);
    for (std::size_t start = 0; start < fan_out; ++start) {
        submit(
            [&, start] {
                for (std::size_t index = start; index < count; index += fan_out) {
                    fn(index);
                }
                if (remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    std::lock_guard<std::mutex> guard(done_mutex);
                    done_cv.notify_all();
                }
            },
            TaskPriority::High);
    }
    {
        std::unique_lock<std::mutex> lock(done_mutex);
        done_cv.wait(lock, [&remaining] { return remaining.load(std::memory_order_acquire) == 0; });
    }
}

void ThreadPool::wait_idle() {
    std::unique_lock<std::mutex> lock(idle_mutex_);
    idle_cv_.wait(lock, [this] { return pending_.load(std::memory_order_acquire) == 0; });
}

void ThreadPool::shutdown() {
    if (stopping_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    for (auto& queue : queues_) {
        std::lock_guard<std::mutex> guard(queue->mutex);
        pending_.fetch_sub(queue->size(), std::memory_order_acq_rel);
        queue->high.clear();
        queue->normal.clear();
    }
    {
        std::lock_guard<std::mutex> guard(idle_mutex_);
        idle_cv_.notify_all();
    }
    for (std::thread& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    workers_.clear();
}

std::size_t ThreadPool::pending_tasks() const noexcept {
    return pending_.load(std::memory_order_acquire);
}

}  // namespace obsidian::base
