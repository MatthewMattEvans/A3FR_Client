#pragma once

#include <functional>

namespace a3fr {

// Bounded asynchronous task queue so RVExtension calls never block Arma's main thread.
class WorkerQueue {
public:
    static WorkerQueue& Instance();

    // Enqueues a task; starts the worker thread lazily on first call.
    bool Enqueue(std::function<void()> task);

    // Signals graceful stop and joins the worker (never call from DllMain).
    void Shutdown();

    bool IsRunning() const;

private:
    WorkerQueue() = default;
};

} // namespace a3fr
