#pragma once

#include "cpplinq/async/task.h"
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
    explicit DefaultThreadPool(size_t thread_count = 0) {
        if (thread_count == 0) {
            unsigned int hc = std::thread::hardware_concurrency();
            thread_count = hc > 0 ? hc : 4;
            if (thread_count < 2) thread_count = 2;
        }
        workers_.reserve(thread_count);
        for (size_t i = 0; i < thread_count; ++i) {
            workers_.emplace_back([this]() {
                worker_loop();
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
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) {
                throw DbException("Cannot post work to stopped DefaultThreadPool");
            }
            tasks_.push(std::move(work));
        }
        cv_.notify_one();
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) {
                t.join();
            }
        }
        workers_.clear();
    }

    size_t thread_count() const noexcept {
        return workers_.size();
    }

private:
    void worker_loop() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() {
                    return stopping_ || !tasks_.empty();
                });
                if (stopping_ && tasks_.empty()) {
                    return;
                }
                task = std::move(tasks_.front());
                tasks_.pop();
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

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> tasks_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
};

inline std::shared_ptr<IAsyncExecutor>& default_executor_instance() {
    static std::shared_ptr<IAsyncExecutor> instance = std::make_shared<DefaultThreadPool>();
    return instance;
}

inline std::shared_ptr<IAsyncExecutor> get_default_executor() {
    return default_executor_instance();
}

inline void set_default_executor(std::shared_ptr<IAsyncExecutor> executor) {
    default_executor_instance() = std::move(executor);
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
inline auto schedule(std::shared_ptr<IAsyncExecutor> executor, Fn&& fn)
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
