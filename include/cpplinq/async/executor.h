#pragma once

#include "cpplinq/async/task.h"
#include <atomic>
#include <functional>
#include <memory>
#include <queue>
#include <thread>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <type_traits>

namespace cpplinq {

class IAsyncExecutor {
public:
    virtual ~IAsyncExecutor() = default;
    virtual void post(std::function<void()> work) = 0;
};

class DefaultThreadPool : public IAsyncExecutor {
public:
    explicit DefaultThreadPool(size_t thread_count = 0, size_t capacity = 1024) {
        state_->capacity = capacity ? capacity : 1;
        if (thread_count == 0) {
            unsigned int hc = std::thread::hardware_concurrency();
            thread_count = hc > 0 ? hc : 4;
            if (thread_count < 2) thread_count = 2;
        }
        workers_.reserve(thread_count);
        for (size_t i = 0; i < thread_count; ++i) {
            workers_.emplace_back([state = state_]() {
                worker_loop(*state);
            });
        }
    }

    ~DefaultThreadPool() override {
        shutdown();
    }

    DefaultThreadPool(const DefaultThreadPool&) = delete;
    DefaultThreadPool& operator=(const DefaultThreadPool&) = delete;

    void post(std::function<void()> work) override {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->stopping) {
                throw DbException("Cannot post work to stopped DefaultThreadPool");
            }
            if (state_->tasks.size() >= state_->capacity) throw DbException("Executor queue is full");
            state_->tasks.push(std::move(work));
        }
        state_->cv.notify_one();
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->stopping) return;
            state_->stopping = true;
        }
        state_->cv.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) {
                if (t.get_id() == std::this_thread::get_id()) t.detach();
                else t.join();
            }
        }
    }

    size_t thread_count() const noexcept {
        std::lock_guard lock(state_->mutex);
        return state_->stopping ? 0 : workers_.size();
    }

private:
    // A worker can release the last executor owner when a coroutine finishes.
    struct State {
        std::queue<std::function<void()>> tasks;
        std::mutex mutex;
        std::condition_variable cv;
        bool stopping = false;
        size_t capacity = 0;
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::vector<std::thread> workers_;

    static void worker_loop(State& state) {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(state.mutex);
                state.cv.wait(lock, [&state]() {
                    return state.stopping || !state.tasks.empty();
                });
                if (state.stopping && state.tasks.empty()) {
                    return;
                }
                task = std::move(state.tasks.front());
                state.tasks.pop();
            }
            if (task) {
                try {
                    task();
                } catch (...) {
                    // Suppress uncaught exception to avoid worker thread termination
                }
            }
        }
    }

};

inline std::atomic<std::shared_ptr<IAsyncExecutor>>& default_executor_instance() {
    static std::atomic<std::shared_ptr<IAsyncExecutor>> instance{std::make_shared<DefaultThreadPool>()};
    return instance;
}

inline std::shared_ptr<IAsyncExecutor> get_default_executor() {
    return default_executor_instance().load();
}

inline void set_default_executor(std::shared_ptr<IAsyncExecutor> executor) {
    if (!executor) throw DbException("Default executor cannot be null");
    default_executor_instance().store(std::move(executor));
}

struct schedule_awaiter {
    std::shared_ptr<IAsyncExecutor> executor;

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) const {
        executor->post([h]() {
            h.resume();
        });
    }
    void await_resume() const noexcept {}
};

inline schedule_awaiter schedule_on(std::shared_ptr<IAsyncExecutor> executor) {
    if (!executor) {
        executor = get_default_executor();
    }
    return schedule_awaiter{std::move(executor)};
}

template <typename Fn>
inline auto schedule(std::shared_ptr<IAsyncExecutor> executor, Fn fn)
    -> Task<std::decay_t<std::invoke_result_t<Fn>>> {
    using ReturnType = std::decay_t<std::invoke_result_t<Fn>>;
    co_await schedule_on(executor);
    if constexpr (std::is_void_v<ReturnType>) {
        fn();
        co_return;
    } else {
        co_return fn();
    }
}

} // namespace cpplinq
