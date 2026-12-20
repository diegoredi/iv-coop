#include "game/main_thread_queue.hpp"

#include <algorithm>
#include <utility>

namespace ivcoop::game {

void MainThreadQueue::Enqueue(Task task) {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.push_back({std::move(task), std::nullopt});
}

void MainThreadQueue::EnqueueTransient(Task task, uint64_t expires_at_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (transient_count_ == kMaxTransientTasks) {
        const auto oldest = std::ranges::find_if(queue_, [](const QueuedTask& queued) { return queued.expires_at_ms.has_value(); });
        queue_.erase(oldest);
        --transient_count_;
    }
    queue_.push_back({std::move(task), expires_at_ms});
    ++transient_count_;
}

void MainThreadQueue::Drain(uint64_t now_ms) {
    std::deque<QueuedTask> local;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        local.swap(queue_);
        transient_count_ = 0;
    }
    for (const auto& task : local) {
        if (!task.expires_at_ms || now_ms < *task.expires_at_ms) task.run();
    }
}

void MainThreadQueue::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    transient_count_ = 0;
}

} // namespace ivcoop::game
