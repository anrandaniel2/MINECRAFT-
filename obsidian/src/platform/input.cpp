#include <algorithm>
#include <mutex>
#include <vector>

#include "obsidian/platform/platform.hpp"

namespace obsidian::platform {
namespace {

std::mutex g_event_mutex;
std::vector<InputEvent> g_events;

}  // namespace

void push_event(const InputEvent& event) {
    std::lock_guard<std::mutex> guard(g_event_mutex);
    // A resize storm must not grow the queue without bound; only the newest resize matters.
    if (event.type == InputEventType::Resize) {
        g_events.erase(std::remove_if(g_events.begin(), g_events.end(),
                                      [](const InputEvent& queued) {
                                          return queued.type == InputEventType::Resize;
                                      }),
                       g_events.end());
    }
    g_events.push_back(event);
}

std::size_t drain_events(std::vector<InputEvent>& out) {
    std::lock_guard<std::mutex> guard(g_event_mutex);
    const std::size_t count = g_events.size();
    out.insert(out.end(), g_events.begin(), g_events.end());
    g_events.clear();
    return count;
}

void clear_events() {
    std::lock_guard<std::mutex> guard(g_event_mutex);
    g_events.clear();
}

}  // namespace obsidian::platform
