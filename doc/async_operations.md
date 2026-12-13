# Asynchronous Operations Guide

This document details the asynchronous architecture, C++20 coroutine engine, thread pool scheduling, connection pool acquisition, chunked streaming, and interoperability bridges in **`cpplinq`**.

---

## 1. Architecture Overview

`cpplinq` wraps synchronous driver calls in C++20 coroutines (`Task<T>`). Query and CRUD coroutines schedule database work on an `IAsyncExecutor`. A driver call can block the thread that executes it.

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
                              └──────────────┬────────────┘
                                             │
                              ┌──────────────▼────────────┐
                              │  Synchronous driver call │
                              └───────────────────────────┘
```

The default executor uses a worker pool with a queue of 1,024 jobs. Pass a different capacity as the second argument to `DefaultThreadPool(thread_count, capacity)`. A full queue rejects new work with `DbException`. Context operations use the context executor, query builders accept a per-call executor, and prepared queries use the default executor.

Tasks start when awaited or consumed through `.get()` or `.to_future()`. A query task copies its builder. CRUD tasks own their argument values, and raw SQL tasks copy the SQL text. Keep the context, prepared statements, leases, and any storage referenced by views or pointers alive through completion. Keep a stream alive while awaiting its methods. Use separate connections for concurrent operations.

---

## 2. Asynchronous Queries with `QueryBuilder`

Query materialization, scalar aggregates, existence checks, updates, and deletes have coroutine methods returning `Task<T>`.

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
    std::vector<expr::AssignExpr> assignments{users_table["status"] = "active"};
    size_t updated = co_await db.from(users_table)
                               .where(users_table["status"] == "pending")
                               .update_async(std::move(assignments));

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

    const User alice{.name = "Alice", .age = 30};
    int64_t id = co_await db.insert_async(users_table, alice);

    std::vector<User> bulk = {
        {.name = "Bob", .age = 25},
        {.name = "Charlie", .age = 35}
    };
    co_await db.insert_many_async(users_table, bulk, 50);

    const std::vector<int64_t> ids{1, 2};
    co_await db.delete_many_async(users_table, ids);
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
                 .prepare_update<std::string, int>(std::vector<expr::AssignExpr>{
                     users_table["age"] = param<int>(1)
                 });

    size_t affected = co_await cmd.execute_async(std::string("Alice"), 31);
}
```

---

## 6. Asynchronous Connection Pool Acquisition

`acquire_async()` schedules acquisition on the selected executor. Waiting for capacity occupies a worker, and opening a connection happens outside the pool lock. If work holding a lease needs the same executor to finish, reserve enough workers for that work or use a separate executor for acquisition.

The wait for capacity uses `PoolConfig::acquire_timeout` unless `ExecutionOptions::query_timeout_seconds` overrides it. Time in the executor queue and driver connection setup are separate. A stop request interrupts the capacity wait with `OperationCancelled`. Timeout and pool closure raise `DbException`.

```cpp
Task<void> handle_request(std::shared_ptr<ConnectionPool<sqlite>> pool) {
    // Acquire leased connection asynchronously
    PooledConnection<sqlite> conn = co_await pool->acquire_async();
    auto ctx = conn.get_context();

    auto users = co_await ctx.from(users_table).to_list_async();
} // The lease returns to the pool on scope exit.
```

### Context Scope Helper

`with_context_async()` waits for a lease and invokes an ordinary synchronous callback within that lease. Return materialized data from the callback. A returned reader, stream, or query can outlive the connection lease it depends on.

```cpp
std::optional<User> find_first_user(DbContext<sqlite>& ctx) {
    return ctx.from(users_table).where(users_table["id"] == 1).first();
}

Task<std::optional<User>> run_pooled(std::shared_ptr<ConnectionPool<sqlite>> pool) {
    co_return co_await pool->with_context_async(find_first_user);
}
```

---

## 7. Chunked Streaming with `stream_async()`

Query-builder `stream_async()` returns an `AsyncEntityStream`, and `IConnection::stream_async()` returns an `AsyncRowStream`. The first awaited `next()` prepares and executes the query on the executor. Each refill reads up to 64 rows. Opening errors surface on the first read.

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

- `next()` can consume a buffered row without an executor hop. Copy the current row or entity if it needs to survive the next advance.
- An entity stream can be drained into a list with `co_await stream.to_list_async()`. A raw row stream is consumed with `next()`.
- Keep the connection, and any lease it came from, alive until the stream is destroyed.

---

## 8. Cooperative Cancellation & Timeouts

Query-builder operations check cancellation before execution and forward supplied timeouts and stop tokens to prepared statements. Streams also check cancellation before returning buffered rows. Driver support determines whether an active call can be interrupted. SQLite applies the timeout to lock contention. SQLite, PostgreSQL, and MySQL use connection settings that can persist for subsequent operations on the same connection.

```cpp
Task<void> cancellable_query(DbContext<sqlite>& db, std::stop_token stop_token) {
    ExecutionOptions options;
    options.stop_token = stop_token;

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
auto query = db.from(users_table);
Task<size_t> task = query.count_async();
size_t count = task.get();

// Or run an async lambda synchronously:
run_blocking([&]() -> Task<void> {
    co_await db.truncate_async(users_table);
}());
```

### 2. Standard `std::future<T>` Bridge:
```cpp
auto query = db.from(users_table);
Task<ChunkedList<User, 64>> task = query.to_list_async();
std::future<ChunkedList<User, 64>> fut = task.to_future();

// Wait or check status
auto result = fut.get();
```

---

## 10. Custom Executors

Implement `IAsyncExecutor` to route database tasks through custom thread pools, Boost.ASIO `io_context`, libuv, or event loops:

```cpp
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>

class AsioExecutor : public IAsyncExecutor {
public:
    explicit AsioExecutor(boost::asio::io_context& ioc) : ioc_(ioc) {}
    void post(std::function<void()> work) override {
        boost::asio::post(ioc_, std::move(work));
    }
private:
    boost::asio::io_context& ioc_;
};

// Run a query on the io_context
boost::asio::io_context ioc;
auto my_exec = std::make_shared<AsioExecutor>(ioc);
auto db = cpplinq::connect<sqlite>(":memory:", my_exec);
db.ensure_table(users_table);
auto query = db.from(users_table);
auto result = query.count_async({}, my_exec).to_future();
ioc.run();
auto count = result.get();
```

Run the executor while awaiting its tasks. Calls to `.get()` and `run_blocking()` wait on the calling thread, so use them from a thread that is free to wait without preventing the executor from running the task.
