#pragma once

#include <coroutine>
#include <variant>
#include <exception>
#include <utility>
#include <mutex>
#include <condition_variable>
#include <future>
#include <type_traits>
#include "cpplinq/driver/connection.h"

namespace cpplinq {

template <typename T = void>
class Task;

namespace detail {

struct SyncWaitTask {
    struct promise_type {
        SyncWaitTask get_return_object() noexcept { return SyncWaitTask{}; }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_never final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept {}
    };
};

} // namespace detail

template <typename T>
class Task {
public:
    struct promise_type;
    using handle_type = std::coroutine_handle<promise_type>;

    struct promise_type {
        std::variant<std::monostate, T, std::exception_ptr> storage;
        std::coroutine_handle<> continuation;

        Task get_return_object() noexcept {
            return Task(handle_type::from_promise(*this));
        }

        std::suspend_always initial_suspend() noexcept { return {}; }

        struct final_awaiter {
            bool await_ready() noexcept { return false; }
            std::coroutine_handle<> await_suspend(handle_type h) noexcept {
                auto cont = h.promise().continuation;
                if (cont) return cont;
                return std::noop_coroutine();
            }
            void await_resume() noexcept {}
        };

        final_awaiter final_suspend() noexcept { return {}; }

        void return_value(T value) {
            storage.template emplace<1>(std::move(value));
        }

        void unhandled_exception() noexcept {
            storage.template emplace<2>(std::current_exception());
        }
    };

    Task() noexcept : handle_(nullptr) {}
    explicit Task(handle_type h) noexcept : handle_(h) {}

    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

    Task& operator=(Task&& other) noexcept {
        if (this != &other) {
            if (handle_) handle_.destroy();
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }

    ~Task() {
        if (handle_) handle_.destroy();
    }

    bool is_valid() const noexcept { return handle_ != nullptr; }

    bool await_ready() const noexcept {
        return !handle_ || handle_.done();
    }

    std::coroutine_handle<> await_suspend(std::coroutine_handle<> awaiting_coroutine) noexcept {
        handle_.promise().continuation = awaiting_coroutine;
        return handle_;
    }

    T await_resume() {
        if (!handle_) throw DbException("Awaiting an invalid or moved Task");
        auto& prom = handle_.promise();
        if (std::holds_alternative<std::exception_ptr>(prom.storage)) {
            std::rethrow_exception(std::get<std::exception_ptr>(prom.storage));
        }
        return std::move(std::get<1>(prom.storage));
    }

    T get() {
        if (!handle_) throw DbException("Task is empty or has been moved");
        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        std::variant<std::monostate, T, std::exception_ptr> out;

        auto waiter = [](Task<T> t, std::mutex& m, std::condition_variable& c, bool& d,
                         std::variant<std::monostate, T, std::exception_ptr>& res) -> detail::SyncWaitTask {
            try {
                auto val = co_await t;
                std::lock_guard<std::mutex> lk(m);
                res.template emplace<1>(std::move(val));
            } catch (...) {
                std::lock_guard<std::mutex> lk(m);
                res.template emplace<2>(std::current_exception());
            }
            {
                std::lock_guard<std::mutex> lk(m);
                d = true;
            }
            c.notify_all();
        };

        waiter(std::move(*this), mtx, cv, done, out);

        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [&]() { return done; });

        if (std::holds_alternative<std::exception_ptr>(out)) {
            std::rethrow_exception(std::get<std::exception_ptr>(out));
        }
        return std::move(std::get<1>(out));
    }

    std::future<T> to_future() {
        auto prom = std::make_shared<std::promise<T>>();
        auto fut = prom->get_future();
        auto runner = [](Task<T> t, std::shared_ptr<std::promise<T>> p) -> detail::SyncWaitTask {
            try {
                p->set_value(co_await t);
            } catch (...) {
                p->set_exception(std::current_exception());
            }
        };
        runner(std::move(*this), prom);
        return fut;
    }

private:
    handle_type handle_;
};

// Specialization for void
template <>
class Task<void> {
public:
    struct promise_type;
    using handle_type = std::coroutine_handle<promise_type>;

    struct promise_type {
        std::exception_ptr exception;
        std::coroutine_handle<> continuation;

        Task get_return_object() noexcept {
            return Task(handle_type::from_promise(*this));
        }

        std::suspend_always initial_suspend() noexcept { return {}; }

        struct final_awaiter {
            bool await_ready() noexcept { return false; }
            std::coroutine_handle<> await_suspend(handle_type h) noexcept {
                auto cont = h.promise().continuation;
                if (cont) return cont;
                return std::noop_coroutine();
            }
            void await_resume() noexcept {}
        };

        final_awaiter final_suspend() noexcept { return {}; }

        void return_void() noexcept {}

        void unhandled_exception() noexcept {
            exception = std::current_exception();
        }
    };

    Task() noexcept : handle_(nullptr) {}
    explicit Task(handle_type h) noexcept : handle_(h) {}

    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

    Task& operator=(Task&& other) noexcept {
        if (this != &other) {
            if (handle_) handle_.destroy();
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }

    ~Task() {
        if (handle_) handle_.destroy();
    }

    bool is_valid() const noexcept { return handle_ != nullptr; }

    bool await_ready() const noexcept {
        return !handle_ || handle_.done();
    }

    std::coroutine_handle<> await_suspend(std::coroutine_handle<> awaiting_coroutine) noexcept {
        handle_.promise().continuation = awaiting_coroutine;
        return handle_;
    }

    void await_resume() {
        if (!handle_) throw DbException("Awaiting an invalid or moved Task");
        auto& prom = handle_.promise();
        if (prom.exception) {
            std::rethrow_exception(prom.exception);
        }
    }

    void get() {
        if (!handle_) throw DbException("Task is empty or has been moved");
        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        std::exception_ptr out_ex;

        auto waiter = [](Task<void> t, std::mutex& m, std::condition_variable& c, bool& d,
                         std::exception_ptr& ex) -> detail::SyncWaitTask {
            try {
                co_await t;
            } catch (...) {
                std::lock_guard<std::mutex> lk(m);
                ex = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lk(m);
                d = true;
            }
            c.notify_all();
        };

        waiter(std::move(*this), mtx, cv, done, out_ex);

        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [&]() { return done; });

        if (out_ex) {
            std::rethrow_exception(out_ex);
        }
    }

    std::future<void> to_future() {
        auto prom = std::make_shared<std::promise<void>>();
        auto fut = prom->get_future();
        auto runner = [](Task<void> t, std::shared_ptr<std::promise<void>> p) -> detail::SyncWaitTask {
            try {
                co_await t;
                p->set_value();
            } catch (...) {
                p->set_exception(std::current_exception());
            }
        };
        runner(std::move(*this), prom);
        return fut;
    }

private:
    handle_type handle_;
};

template <typename T>
inline T run_blocking(Task<T> task) {
    return task.get();
}

inline void run_blocking(Task<void> task) {
    task.get();
}

} // namespace cpplinq
