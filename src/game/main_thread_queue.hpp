#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>

namespace ivcoop::game {

// Marshals work from networking/audio threads onto the GTA IV main tick thread.
class MainThreadQueue {
public:
    using Task = std::function<void()>;
    static constexpr std::size_t kMaxTransientTasks = 128;

    void Enqueue(Task task);
    // Expirable work shares FIFO order with reliable work while it remains pending.
    void EnqueueTransient(Task task, uint64_t expires_at_ms);
    void Drain(uint64_t now_ms);
    void Clear();

private:
    struct QueuedTask {
        Task run;
        std::optional<uint64_t> expires_at_ms;
    };

    std::mutex mutex_;
    std::deque<QueuedTask> queue_;
    std::size_t transient_count_ = 0;
};

} // namespace ivcoop::game
