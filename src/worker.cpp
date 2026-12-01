#include "a3fr/worker.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace a3fr {

namespace {

constexpr std::size_t kMaxPendingTasks = 64;

std::mutex g_queueMutex;
std::condition_variable g_queueCv;
std::deque<std::function<void()>> g_tasks;
std::thread g_worker;
bool g_stop = false;
std::atomic<bool> g_running{false};

void WorkerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(g_queueMutex);
            g_queueCv.wait(lock, [] { return g_stop || !g_tasks.empty(); });
            if (g_stop && g_tasks.empty()) {
                break;
            }
            task = std::move(g_tasks.front());
            g_tasks.pop_front();
        }
        try {
            if (task) {
                task();
            }
        } catch (...) {
            // Never allow an uncaught exception to terminate the Arma 3 process.
        }
    }
    g_running.store(false, std::memory_order_release);
}

} // namespace

WorkerQueue& WorkerQueue::Instance() {
    static WorkerQueue instance;
    return instance;
}

bool WorkerQueue::Enqueue(std::function<void()> task) {
    std::lock_guard<std::mutex> lock(g_queueMutex);
    if (g_tasks.size() >= kMaxPendingTasks) {
        return false;
    }
    if (!g_worker.joinable()) {
        g_stop = false;
        g_running.store(true, std::memory_order_release);
        g_worker = std::thread(WorkerLoop);
    }
    g_tasks.push_back(std::move(task));
    g_queueCv.notify_one();
    return true;
}

void WorkerQueue::Shutdown() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(g_queueMutex);
        if (!g_worker.joinable()) {
            return;
        }
        g_stop = true;
        g_tasks.clear();
        toJoin = std::move(g_worker);
    }
    g_queueCv.notify_all();
    if (toJoin.joinable()) {
        toJoin.join();
    }
}

bool WorkerQueue::IsRunning() const {
    return g_running.load(std::memory_order_acquire);
}

} // namespace a3fr
