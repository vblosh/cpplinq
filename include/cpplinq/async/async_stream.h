#pragma once

#include "cpplinq/async/task.h"
#include "cpplinq/async/executor.h"
#include "cpplinq/driver/connection.h"
#include "cpplinq/core/streaming.h"
#include "cpplinq/core/chunked_buffer.h"
#include <memory>
#include <vector>
#include <optional>
#include <stop_token>
#include <functional>

namespace cpplinq {

namespace detail {

// Own the SQL and bindings until the first chunk is requested on a worker.
struct PendingStream {
    IConnection& connection;
    std::string sql;
    std::vector<BoundValue> params;
};

class StreamSource {
protected:
    StreamSource(std::unique_ptr<IPreparedStatement> stmt, std::unique_ptr<IDataReader> reader,
                 ExecutionOptions options, std::shared_ptr<IAsyncExecutor> executor)
        : stmt_(std::move(stmt)), reader_(std::move(reader)), options_(std::move(options)),
          executor_(executor ? std::move(executor) : get_default_executor()) {}

    StreamSource(PendingStream pending, ExecutionOptions options, std::shared_ptr<IAsyncExecutor> executor)
        : StreamSource(nullptr, nullptr, std::move(options), std::move(executor)) {
        pending_.emplace(std::move(pending));
    }

    void check_cancelled() const {
        if (options_.stop_token && options_.stop_token->stop_requested())
            throw OperationCancelled("Async stream cancelled");
    }

    void open() {
        check_cancelled();
        if (!pending_) return;
        auto pending = std::move(*pending_);
        pending_.reset();
        stmt_ = pending.connection.prepare(pending.sql);
        if (options_.query_timeout_seconds) stmt_->set_timeout(*options_.query_timeout_seconds);
        if (options_.stop_token) stmt_->set_stop_token(*options_.stop_token);
        for (size_t i = 0; i < pending.params.size(); ++i)
            stmt_->bind(static_cast<int>(i), pending.params[i]);
        check_cancelled();
        reader_ = stmt_->execute_query();
    }

    std::unique_ptr<IPreparedStatement> stmt_;
    std::unique_ptr<IDataReader> reader_;
    ExecutionOptions options_;
    std::shared_ptr<IAsyncExecutor> executor_;

private:
    std::optional<PendingStream> pending_;
};

} // namespace detail

class AsyncRowStream : private detail::StreamSource {
public:
    AsyncRowStream(
        std::unique_ptr<IPreparedStatement> stmt,
        std::unique_ptr<IDataReader> reader,
        ExecutionOptions options = {},
        std::shared_ptr<IAsyncExecutor> executor = nullptr
    ) : StreamSource(std::move(stmt), std::move(reader), std::move(options), std::move(executor)) {
        chunk_buffer_.reserve(64);
    }

    AsyncRowStream(detail::PendingStream pending, ExecutionOptions options,
                     std::shared_ptr<IAsyncExecutor> executor)
        : StreamSource(std::move(pending), std::move(options), std::move(executor)) {
        chunk_buffer_.reserve(64);
    }

    AsyncRowStream(AsyncRowStream&&) = default;
    AsyncRowStream& operator=(AsyncRowStream&&) = delete;

    Task<bool> next() {
        check_cancelled();
        if (!started_) {
            started_ = true;
        } else if (chunk_index_ + 1 < chunk_buffer_.size()) {
            ++chunk_index_;
            co_return true;
        }

        if (is_eof_) co_return false;

        co_await schedule_on(executor_);
        open();
        if (!reader_) co_return false;
        chunk_buffer_.clear();
        chunk_index_ = 0;

        while (chunk_buffer_.size() < 64) {
            if (!reader_->next()) {
                is_eof_ = true;
                break;
            }
            if (options_.stop_token.has_value() && options_.stop_token->stop_requested()) {
                is_eof_ = true;
                throw OperationCancelled("AsyncRowStream cancelled by stop_token");
            }
            int cols = reader_->column_count();
            RowRecord rec;
            rec.values.reserve(cols);
            for (int i = 0; i < cols; ++i) {
                if (reader_->is_null(i)) {
                    rec.values.emplace_back(std::monostate{});
                } else {
                    rec.values.emplace_back(reader_->get_value(i));
                }
            }
            chunk_buffer_.push_back(std::move(rec));
        }

        if (chunk_buffer_.empty()) {
            is_eof_ = true;
            co_return false;
        }

        co_return true;
    }

    const RowRecord& current() const {
        return chunk_buffer_[chunk_index_];
    }

    const RowRecord& operator*() const {
        return current();
    }

    const RowRecord* operator->() const {
        return &current();
    }

private:
    std::vector<RowRecord> chunk_buffer_;
    size_t chunk_index_ = 0;
    bool is_eof_ = false;
    bool started_ = false;
};

template <typename Entity, typename Mapper>
class AsyncEntityStream : private detail::StreamSource {
public:
    AsyncEntityStream(
        std::unique_ptr<IPreparedStatement> stmt,
        std::unique_ptr<IDataReader> reader,
        Mapper mapper,
        ExecutionOptions options = {},
        std::shared_ptr<IAsyncExecutor> executor = nullptr
    ) : StreamSource(std::move(stmt), std::move(reader), std::move(options), std::move(executor)), mapper_(std::move(mapper)) {
        chunk_buffer_.reserve(64);
    }

    AsyncEntityStream(detail::PendingStream pending, Mapper mapper, ExecutionOptions options,
                     std::shared_ptr<IAsyncExecutor> executor)
        : StreamSource(std::move(pending), std::move(options), std::move(executor)), mapper_(std::move(mapper)) {
        chunk_buffer_.reserve(64);
    }

    AsyncEntityStream(AsyncEntityStream&&) = default;
    AsyncEntityStream& operator=(AsyncEntityStream&&) = delete;

    Task<bool> next() {
        check_cancelled();
        if (!started_) {
            started_ = true;
        } else if (chunk_index_ + 1 < chunk_buffer_.size()) {
            ++chunk_index_;
            co_return true;
        }

        if (is_eof_) co_return false;

        co_await schedule_on(executor_);
        open();
        if (!reader_) co_return false;
        chunk_buffer_.clear();
        chunk_index_ = 0;

        while (chunk_buffer_.size() < 64) {
            if (!reader_->next()) {
                is_eof_ = true;
                break;
            }
            if (options_.stop_token.has_value() && options_.stop_token->stop_requested()) {
                is_eof_ = true;
                throw OperationCancelled("AsyncEntityStream cancelled by stop_token");
            }
            Entity e{};
            mapper_.map_row(*reader_, e);
            chunk_buffer_.push_back(std::move(e));
        }

        if (chunk_buffer_.empty()) {
            is_eof_ = true;
            co_return false;
        }

        co_return true;
    }

    const Entity& current() const {
        return chunk_buffer_[chunk_index_];
    }

    Entity& current() {
        return chunk_buffer_[chunk_index_];
    }

    const Entity& operator*() const {
        return current();
    }

    const Entity* operator->() const {
        return &current();
    }

    Task<ChunkedList<Entity, 64>> to_list_async() {
        ChunkedList<Entity, 64> list;
        while (co_await next()) {
            list.push_back(current());
        }
        co_return list;
    }

private:
    Mapper mapper_;
    std::vector<Entity> chunk_buffer_;
    size_t chunk_index_ = 0;
    bool is_eof_ = false;
    bool started_ = false;
};

} // namespace cpplinq
