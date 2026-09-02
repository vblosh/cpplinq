# Asynchronous Operations Guide

This document details the asynchronous architecture, C++20 coroutine engine, thread pool scheduling, connection pool acquisition, chunked streaming, and interoperability bridges in **`cpplinq`**.

---

## 1. Architecture Overview

`cpplinq` provides full-stack asynchronous database querying built on standard C++20 coroutines (`Task<T>`) and an extensible executor model (`IAsyncExecutor`).

```
                              ┌───────────────────────────┐
                              │    co_await Query / CRUD  │
                              └─────────────┬─────────────┘
                                            │
                              ┌─────────────▼─────────────┐
                              │       Task<T> Promise     │
                              │    (Symmetric Transfer)   │
                              └─────────────┬─────────────┘
                                            │
                                  co_await schedule_on()
                                            │
                              ┌─────────────▼─────────────┐
                              │      IAsyncExecutor       │
                              │   (DefaultThreadPool /    │
                              │    Boost.ASIO / libuv)    │
                              └───────┬───────────┬───────┘
                                      │           │
                     Worker Execution │           │ Non-blocking Acquire
                                      │           │
                        ┌─────────────▼─┐       ┌─▼──────────────────┐
                        │ Database I/O  │       │   ConnectionPool   │
                        │ Statement/Step│       │  acquire_async()   │
                        └───────────────┘       │ (AsyncWaiter Queue)│
                                                └────────────────────┘
```

### Key Design Principles:
1. **Zero Thread-Blocking in Coroutines**: Non-blocking coroutine suspension via symmetric transfer.
2. **Pluggable Executor**: Default CPU-scaled worker thread pool (`DefaultThreadPool`) with seamless override per query, per context, or per pool.
3. **True Async Connection Pool Acquisition**: When all connections are leased, acquiring coroutines suspend asynchronously and are resumed as soon as another connection is returned.
4. **Prefetched Chunked Async Streaming**: Lazy async stream (`AsyncEntityStream`) prefetches 64 items per async thread hop, eliminating per-row thread dispatch overhead.
5. **Universal Bridge**: Synchronous codebases can consume any async task using `.get()` / `run_blocking()`, or integrate with legacy thread futures using `.to_future()`.

---

## 2. Asynchronous Queries with `QueryBuilder`

Every terminal operation on `QueryBuilder` has an asynchronous coroutine counterpart returning `Task<T>`:

```cpp
#include <cpplinq/cpplinq.hpp>

using namespace cpplinq;

Task<void> run_queries(DbContext<sqlite>& db) {
    // 1. Materialize all matching rows
    ChunkedList<User, 64> users = co_await db.from(users_table)
                                            .where(users_table["age"] >= 21)
                                            .order_by(users_table["name"])
                                            .to_list_async();

    // 2. Fetch first matching entity
    std::optional<User> admin = co_await db.from(users_table)
                                          .where(users_table["role"] == "admin")
                                          .first_async();

    // 3. Count matching entities
    size_t count = co_await db.from(users_table)
                             .where(users_table["active"] == true)
                             .count_async();

    // 4. Aggregations
    std::optional<double> avg_age = co_await db.from(users_table)
                                              .avg_async(users_table["age"]);

    std::optional<double> max_score = co_await db.from(users_table)
                                                .max_val_async(users_table["score"]);

    size_t distinct_cities = co_await db.from(users_table)
                                       .count_distinct_async(users_table["city"]);

    // 5. Exists check
    bool exists = co_await db.from(users_table)
                            .where(users_table["email"] == "test@example.com")
                            .exists_async();

    // 6. Asynchronous Update & Delete
    size_t updated = co_await db.from(users_table)
                               .where(users_table["status"] == "pending")
                               .update_async({users_table["status"] = "active"});

    size_t deleted = co_await db.from(users_table)
                               .where(users_table["status"] == "inactive")
                               .remove_async();
}
```

---

## 3. Multi-Table Joins & Set Operations Async

Joins (`join`, `left_join`, 3-way joins) and set operations (`union_with`, `intersect`, `except_from`) fully support `to_list_async()`, `first_async()`, and `count_async()`.

```cpp
Task<void> run_joins(DbContext<sqlite>& db) {
    // 2-table INNER JOIN async
    auto user_orders = co_await db.from(users_table)
                                  .join(orders_table)
                                  .on(users_table["id"] == orders_table["user_id"])
                                  .order_by(orders_table["id"])
                                  .to_list_async();

    // 3-table JOIN async
    auto full_details = co_await db.from(users_table)
                                   .join(orders_table)
                                   .on(users_table["id"] == orders_table["user_id"])
                                   .join(details_table)
                                   .on(orders_table["id"] == details_table["order_id"])
                                   .to_list_async();

    // Set operations (UNION / INTERSECT / EXCEPT)
    auto q1 = db.from(users_table).where(users_table["age"] < 30);
    auto q2 = db.from(users_table).where(users_table["age"] >= 30);

    auto all_users = co_await q1.union_with(q2).to_list_async();
}
```

---

## 4. `DbContext` Asynchronous CRUD & DDL

`DbContext` provides async operations for entity insertion, bulk modifications, and schema management:

| Method | Return Type | Description |
|---|---|---|
| `ensure_table_async(table)` | `Task<void>` | Asynchronously create table if it does not exist |
| `insert_async(table, entity)` | `Task<int64_t>` | Insert single entity, returns generated primary key |
| `insert_many_async(table, entities, chunk_size)` | `Task<void>` | Batch insert entities in chunks |
| `delete_many_async(table, ids, chunk_size)` | `Task<size_t>` | Batch delete entities by primary keys |
| `update_many_async(table, entities, chunk_size)` | `Task<size_t>` | Batch update entities by primary keys |
| `upsert_async(table, entity, conflicts, updates)` | `Task<size_t>` | Insert or update entity on conflict |
| `upsert_many_async(table, entities, conflicts, updates)` | `Task<size_t>` | Batch upsert entities |
| `truncate_async(table)` | `Task<void>` | Truncate table asynchronously |
| `execute_raw_async(sql)` | `Task<void>` | Execute raw SQL command asynchronously |

```cpp
Task<void> populate(DbContext<sqlite>& db) {
    co_await db.ensure_table_async(users_table);

    int64_t id = co_await db.insert_async(users_table, User{0, "Alice", 30});

    std::vector<User> bulk = {
        {0, "Bob", 25},
        {0, "Charlie", 35}
    };
    co_await db.insert_many_async(users_table, bulk, 50);

    co_await db.delete_many_async(users_table, std::vector<int64_t>{1, 2});
}
```

---

## 5. Reusable Prepared Queries Async

Compiled queries (`PreparedQuery`) and modification commands (`PreparedCommand`) support asynchronous execution with typed parameter binding:

```cpp
Task<void> run_prepared(DbContext<sqlite>& db) {
    auto prep = db.from(users_table)
                  .where(users_table["age"] >= param<int>(0))
                  .prepare<int>();

    // Execute query asynchronously
    ChunkedList<User, 64> users = co_await prep.execute_async(21);

    // Fetch first matching entity
    std::optional<User> first = co_await prep.first_async(30);

    // Prepared command (UPDATE / DELETE)
    auto cmd = db.from(users_table)
                 .where(users_table["name"] == param<std::string>(0))
                 .prepare_update(std::vector<expr::AssignExpr>{
                     users_table["age"] = param<int>(1)
                 });

    size_t affected = co_await cmd.execute_async(std::string("Alice"), 31);
}
```

---

## 6. Asynchronous Connection Pool Acquisition

When acquiring a connection from `ConnectionPool`:
- If an idle connection is available, acquisition completes **synchronously without suspension** (zero overhead).
- If the pool is saturated (all connections in use), the calling coroutine **suspends asynchronously** without blocking any OS thread.
- When another connection is returned via `PooledConnection` destruction or `return_connection()`, waiting coroutines are resumed in FIFO order.

```cpp
Task<void> handle_request(std::shared_ptr<ConnectionPool<sqlite>> pool) {
    // Acquire leased connection asynchronously
    PooledConnection<sqlite> conn = co_await pool->acquire_async();
    auto ctx = conn.get_context();

    auto users = co_await ctx.from(users_table).to_list_async();
} // conn is returned to the pool on scope exit, waking up any suspended acquire_async()
```

### Context Scope Helper:
```cpp
Task<void> run_pooled(std::shared_ptr<ConnectionPool<sqlite>> pool) {
    co_await pool->with_context_async([](auto& ctx) {
        ctx.from(users_table).where(users_table["id"] == 1).first();
    });
}
```

---

## 7. Prefetched Chunked Streaming with `stream_async()`

`stream_async()` produces an `AsyncEntityStream` or `AsyncRowStream`. Instead of context-switching between threads for every single row, rows are fetched in chunks of 64:

```cpp
Task<void> process_large_dataset(DbContext<sqlite>& db) {
    auto stream = db.from(users_table)
                    .order_by(users_table["id"])
                    .stream_async();

    while (co_await stream.next()) {
        const User& user = stream.current();
        // Process user...
    }
}
```

- `co_await stream.next()` returns `true` synchronously while consuming from the current 64-item chunk buffer.
- When the buffer is exhausted, it suspends and offloads the next chunk read to the async executor.
- Stream can also be drained asynchronously via `co_await stream.to_list_async()`.

---

## 8. Cooperative Cancellation & Timeouts

Pass `ExecutionOptions` with a `std::stop_token` and/or timeout to any async operation:

```cpp
Task<void> cancellable_query(DbContext<sqlite>& db, std::stop_token stop_token) {
    ExecutionOptions options;
    options.stop_token = stop_token;
    options.query_timeout_seconds = 5;

    try {
        auto list = co_await db.from(users_table).to_list_async(options);
    } catch (const OperationCancelled& ex) {
        // Handle cancellation gracefully
    }
}
```

---

## 9. Non-Coroutine Interoperability

For synchronous threads or integration with existing thread pools:

### 1. Synchronous `.get()` / `run_blocking()`:
```cpp
// Run coroutine and block calling thread until completion
Task<size_t> task = db.from(users_table).count_async();
size_t count = task.get();

// Or run an async lambda synchronously:
run_blocking([&]() -> Task<void> {
    co_await db.truncate_async(users_table);
}());
```

### 2. Standard `std::future<T>` Bridge:
```cpp
Task<ChunkedList<User, 64>> task = db.from(users_table).to_list_async();
std::future<ChunkedList<User, 64>> fut = task.to_future();

// Wait or check status
auto result = fut.get();
```

---

## 10. Custom Executors

Implement `IAsyncExecutor` to route database tasks through custom thread pools, Boost.ASIO `io_context`, libuv, or event loops:

```cpp
class AsioExecutor : public IAsyncExecutor {
public:
    explicit AsioExecutor(boost::asio::io_context& ioc) : ioc_(ioc) {}
    void post(std::function<void()> work) override {
        boost::asio::post(ioc_, std::move(work));
    }
private:
    boost::asio::io_context& ioc_;
};

// Set on DbContext or pass per query:
auto my_exec = std::make_shared<AsioExecutor>(ioc);
auto db = cpplinq::connect<sqlite>(":memory:", my_exec);
```
