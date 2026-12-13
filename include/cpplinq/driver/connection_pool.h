#pragma once

#include "cpplinq/driver/connection.h"
#include "cpplinq/core/db_context.h"
#include "cpplinq/async/task.h"
#include "cpplinq/async/executor.h"
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>
#include <stop_token>
#include <string>
#include <functional>
#include <optional>
#include <stdexcept>

namespace cpplinq {

struct PoolConfig {
    size_t min_connections = 1;
    size_t max_connections = 10;
    std::chrono::milliseconds acquire_timeout{5000};
};

template <typename Backend>
class ConnectionPool;

template <typename Backend>
class PooledConnection {
public:
    PooledConnection() = default;

    PooledConnection(std::shared_ptr<ConnectionPool<Backend>> pool, std::unique_ptr<IConnection> conn)
        : pool_(std::move(pool)), conn_(std::move(conn)) {}

    PooledConnection(const PooledConnection&) = delete;
    PooledConnection& operator=(const PooledConnection&) = delete;

    PooledConnection(PooledConnection&& other) noexcept
        : pool_(std::move(other.pool_)), conn_(std::move(other.conn_)) {}

    PooledConnection& operator=(PooledConnection&& other) noexcept {
        if (this != &other) {
            release();
            pool_ = std::move(other.pool_);
            conn_ = std::move(other.conn_);
        }
        return *this;
    }

    ~PooledConnection() {
        release();
    }

    IConnection& get() {
        if (!conn_) throw DbException("PooledConnection is invalid or has been moved");
        return *conn_;
    }
    const IConnection& get() const {
        if (!conn_) throw DbException("PooledConnection is invalid or has been moved");
        return *conn_;
    }

    IConnection* operator->() { return &get(); }
    const IConnection* operator->() const { return &get(); }

    IConnection& operator*() { return get(); }
    const IConnection& operator*() const { return get(); }

    bool is_valid() const noexcept { return conn_ != nullptr; }
    explicit operator bool() const noexcept { return is_valid(); }

    DbContext<Backend> get_context() {
        return DbContext<Backend>(get());
    }

private:
    void release();

    std::shared_ptr<ConnectionPool<Backend>> pool_;
    std::unique_ptr<IConnection> conn_;
};

template <typename Backend>
class ConnectionPool : public std::enable_shared_from_this<ConnectionPool<Backend>> {
public:
    static std::shared_ptr<ConnectionPool<Backend>> create(
        std::string connection_string,
        PoolConfig config = PoolConfig{}
    ) {
        auto pool = std::shared_ptr<ConnectionPool<Backend>>(
            new ConnectionPool<Backend>(std::move(connection_string), config)
        );
        pool->initialize();
        return pool;
    }

    ~ConnectionPool() {
        close();
    }

    ConnectionPool(const ConnectionPool&) = delete;
    ConnectionPool& operator=(const ConnectionPool&) = delete;

    PooledConnection<Backend> acquire() {
        auto lease = try_acquire(config_.acquire_timeout);
        if (!lease) {
            if (is_closed()) throw DbException("Cannot acquire connection: ConnectionPool is closed");
            throw DbException("Connection acquisition timed out after " +
                              std::to_string(config_.acquire_timeout.count()) + "ms");
        }
        return std::move(*lease);
    }

    std::optional<PooledConnection<Backend>> try_acquire(
        std::chrono::milliseconds timeout, std::stop_token stop = {}
    ) {
        std::unique_lock lock(mutex_);
        bool ready = cv_.wait_for(lock, stop, timeout, [this] {
            return closed_ || !idle_connections_.empty() || total_connections_ < config_.max_connections;
        });
        if (stop.stop_requested()) throw OperationCancelled("Connection acquisition cancelled");
        if (closed_ || !ready) return std::nullopt;

        if (!idle_connections_.empty()) {
            auto conn = std::move(idle_connections_.back());
            idle_connections_.pop_back();
            return PooledConnection<Backend>(this->shared_from_this(), std::move(conn));
        }

        // Reserve capacity before opening a potentially slow connection outside the lock.
        ++total_connections_;
        lock.unlock();
        std::unique_ptr<IConnection> conn;
        try {
            conn = create_new_connection();
        } catch (...) {
            lock.lock();
            --total_connections_;
            cv_.notify_one();
            throw;
        }
        PooledConnection<Backend> lease(this->shared_from_this(), std::move(conn));
        if (stop.stop_requested()) throw OperationCancelled("Connection acquisition cancelled");
        if (is_closed()) return std::nullopt;
        return lease;
    }

    template <typename Func>
    decltype(auto) with_connection(Func&& fn) {
        auto conn = acquire();
        return fn(*conn);
    }

    template <typename Func>
    decltype(auto) with_context(Func&& fn) {
        auto conn = acquire();
        auto ctx = conn.get_context();
        return fn(ctx);
    }

    Task<PooledConnection<Backend>> acquire_async(std::shared_ptr<IAsyncExecutor> exec = nullptr) {
        return acquire_async(ExecutionOptions{}, std::move(exec));
    }

    Task<PooledConnection<Backend>> acquire_async(ExecutionOptions options,
                                                  std::shared_ptr<IAsyncExecutor> exec = nullptr) {
        auto timeout = options.query_timeout_seconds
            ? std::chrono::milliseconds(std::chrono::seconds(*options.query_timeout_seconds))
            : config_.acquire_timeout;
        return schedule(std::move(exec), [pool = this->shared_from_this(), timeout, options] {
            auto lease = pool->try_acquire(timeout, options.stop_token.value_or(std::stop_token{}));
            if (!lease) {
                if (pool->is_closed()) throw DbException("ConnectionPool is closed");
                throw DbException("Connection acquisition timed out");
            }
            return std::move(*lease);
        });
    }

    template <typename Func>
    auto with_connection_async(Func fn, std::shared_ptr<IAsyncExecutor> exec = nullptr) {
        return with_lease_async<false>(acquire_async(std::move(exec)), std::move(fn));
    }

    template <typename Func>
    auto with_context_async(Func fn, std::shared_ptr<IAsyncExecutor> exec = nullptr) {
        return with_lease_async<true>(acquire_async(std::move(exec)), std::move(fn));
    }

    size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return total_connections_;
    }

    size_t idle_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return idle_connections_.size();
    }

    size_t active_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return total_connections_ - idle_connections_.size();
    }

    size_t max_size() const noexcept {
        return config_.max_connections;
    }

    bool is_closed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    void close() {
        std::vector<std::unique_ptr<IConnection>> to_close;
        {
            std::lock_guard lock(mutex_);
            if (closed_) return;
            closed_ = true;
            to_close = std::move(idle_connections_);
            total_connections_ -= to_close.size();
        }
        cv_.notify_all();
        for (auto& conn : to_close) {
            try { conn->close(); } catch (...) {}
        }
    }

    void return_connection(std::unique_ptr<IConnection> conn) {
        if (!conn) return;
        {
            std::lock_guard lock(mutex_);
            if (closed_ || !conn->is_open()) --total_connections_;
            else idle_connections_.push_back(std::move(conn));
        }
        cv_.notify_one();
        if (conn && conn->is_open()) {
            try { conn->close(); } catch (...) {}
        }
    }

private:
    template <bool WithContext, typename Func,
              typename Arg = std::conditional_t<WithContext, DbContext<Backend>, IConnection>>
    static auto with_lease_async(Task<PooledConnection<Backend>> task, Func fn)
        -> Task<std::decay_t<std::invoke_result_t<Func&, Arg&>>> {
        auto lease = co_await task;
        if constexpr (WithContext) {
            auto ctx = lease.get_context();
            co_return fn(ctx);
        } else {
            co_return fn(*lease);
        }
    }

    ConnectionPool(std::string connection_string, PoolConfig config)
        : connection_string_(std::move(connection_string)),
          config_(config) {
        if (config_.max_connections == 0) {
            config_.max_connections = 1;
        }
        if (config_.min_connections > config_.max_connections) {
            config_.min_connections = config_.max_connections;
        }
    }

    void initialize() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < config_.min_connections; ++i) {
            try {
                auto conn = create_new_connection();
                idle_connections_.push_back(std::move(conn));
                total_connections_++;
            } catch (...) {
                // If initial creation fails, proceed with available connections
                break;
            }
        }
    }

    std::unique_ptr<IConnection> create_new_connection() {
        auto conn = make_connection<Backend>(connection_string_);
        conn->open();
        return conn;
    }

    std::string connection_string_;
    PoolConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    std::vector<std::unique_ptr<IConnection>> idle_connections_;
    size_t total_connections_ = 0;
    bool closed_ = false;
};

template <typename Backend>
void PooledConnection<Backend>::release() {
    if (conn_ && pool_) {
        pool_->return_connection(std::move(conn_));
        conn_.reset();
        pool_.reset();
    }
}

// Convenience factory function
template <typename Backend>
std::shared_ptr<ConnectionPool<Backend>> make_pool(
    std::string connection_string,
    PoolConfig config = PoolConfig{}
) {
    return ConnectionPool<Backend>::create(std::move(connection_string), config);
}

} // namespace cpplinq
