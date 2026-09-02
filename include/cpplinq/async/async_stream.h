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

class AsyncRowStream {
public:
    AsyncRowStream(
        std::unique_ptr<IPreparedStatement> stmt,
        std::unique_ptr<IDataReader> reader,
        ExecutionOptions options = {},
        std::shared_ptr<IAsyncExecutor> executor = nullptr
    ) : stmt_(std::move(stmt))
      , reader_(std::move(reader))
      , options_(std::move(options))
      , executor_(executor ? std::move(executor) : get_default_executor())
    {
        chunk_buffer_.reserve(64);
        if (options_.stop_token.has_value() && options_.stop_token->stop_possible() && stmt_) {
            stop_cb_.emplace(*options_.stop_token, [stmt = stmt_.get()]() {
                try { stmt->cancel(); } catch (...) {}
            });
        }
    }

    AsyncRowStream(const AsyncRowStream&) = delete;
    AsyncRowStream& operator=(const AsyncRowStream&) = delete;

    AsyncRowStream(AsyncRowStream&& other) noexcept
        : stmt_(std::move(other.stmt_))
        , reader_(std::move(other.reader_))
        , options_(std::move(other.options_))
        , executor_(std::move(other.executor_))
        , chunk_buffer_(std::move(other.chunk_buffer_))
        , chunk_index_(other.chunk_index_)
        , is_eof_(other.is_eof_)
        , started_(other.started_)
    {
        if (options_.stop_token.has_value() && options_.stop_token->stop_possible() && stmt_) {
            stop_cb_.emplace(*options_.stop_token, [stmt = stmt_.get()]() {
                try { stmt->cancel(); } catch (...) {}
            });
        }
    }

    AsyncRowStream& operator=(AsyncRowStream&& other) noexcept = delete;

    ~AsyncRowStream() = default;

    Task<bool> next() {
        if (!started_) {
            started_ = true;
        } else if (chunk_index_ + 1 < chunk_buffer_.size()) {
            ++chunk_index_;
            co_return true;
        }

        if (is_eof_ || !reader_) {
            is_eof_ = true;
            co_return false;
        }

        co_await schedule_on(executor_);

        if (options_.stop_token.has_value() && options_.stop_token->stop_requested()) {
            is_eof_ = true;
            throw OperationCancelled("AsyncRowStream cancelled by stop_token");
        }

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
    std::unique_ptr<IPreparedStatement> stmt_;
    std::unique_ptr<IDataReader> reader_;
    ExecutionOptions options_;
    std::shared_ptr<IAsyncExecutor> executor_;
    std::vector<RowRecord> chunk_buffer_;
    size_t chunk_index_ = 0;
    bool is_eof_ = false;
    bool started_ = false;
    std::optional<std::stop_callback<std::function<void()>>> stop_cb_;
};

template <typename Entity, typename Mapper>
class AsyncEntityStream {
public:
    AsyncEntityStream(
        std::unique_ptr<IPreparedStatement> stmt,
        std::unique_ptr<IDataReader> reader,
        Mapper mapper,
        ExecutionOptions options = {},
        std::shared_ptr<IAsyncExecutor> executor = nullptr
    ) : stmt_(std::move(stmt))
      , reader_(std::move(reader))
      , mapper_(std::move(mapper))
      , options_(std::move(options))
      , executor_(executor ? std::move(executor) : get_default_executor())
    {
        chunk_buffer_.reserve(64);
        if (options_.stop_token.has_value() && options_.stop_token->stop_possible() && stmt_) {
            stop_cb_.emplace(*options_.stop_token, [stmt = stmt_.get()]() {
                try { stmt->cancel(); } catch (...) {}
            });
        }
    }

    AsyncEntityStream(const AsyncEntityStream&) = delete;
    AsyncEntityStream& operator=(const AsyncEntityStream&) = delete;

    AsyncEntityStream(AsyncEntityStream&& other) noexcept
        : stmt_(std::move(other.stmt_))
        , reader_(std::move(other.reader_))
        , mapper_(std::move(other.mapper_))
        , options_(std::move(other.options_))
        , executor_(std::move(other.executor_))
        , chunk_buffer_(std::move(other.chunk_buffer_))
        , chunk_index_(other.chunk_index_)
        , is_eof_(other.is_eof_)
        , started_(other.started_)
    {
        if (options_.stop_token.has_value() && options_.stop_token->stop_possible() && stmt_) {
            stop_cb_.emplace(*options_.stop_token, [stmt = stmt_.get()]() {
                try { stmt->cancel(); } catch (...) {}
            });
        }
    }

    AsyncEntityStream& operator=(AsyncEntityStream&& other) noexcept = delete;

    ~AsyncEntityStream() = default;

    Task<bool> next() {
        if (!started_) {
            started_ = true;
        } else if (chunk_index_ + 1 < chunk_buffer_.size()) {
            ++chunk_index_;
            co_return true;
        }

        if (is_eof_ || !reader_) {
            is_eof_ = true;
            co_return false;
        }

        co_await schedule_on(executor_);

        if (options_.stop_token.has_value() && options_.stop_token->stop_requested()) {
            is_eof_ = true;
            throw OperationCancelled("AsyncEntityStream cancelled by stop_token");
        }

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
    std::unique_ptr<IPreparedStatement> stmt_;
    std::unique_ptr<IDataReader> reader_;
    Mapper mapper_;
    ExecutionOptions options_;
    std::shared_ptr<IAsyncExecutor> executor_;
    std::vector<Entity> chunk_buffer_;
    size_t chunk_index_ = 0;
    bool is_eof_ = false;
    bool started_ = false;
    std::optional<std::stop_callback<std::function<void()>>> stop_cb_;
};

} // namespace cpplinq
