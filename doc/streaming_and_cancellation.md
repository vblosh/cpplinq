# Streaming, Cooperative Cancellation & Driver Capabilities

This document details the streaming range engine, execution options with timeouts, cooperative cancellation via `std::stop_token`, explicit statement cancellation, and driver introspection in **`cpplinq`**.

---

## 1. Overview & Architecture

```
                                  ┌───────────────────────────┐
                                  │     ExecutionOptions      │
                                  │  - query_timeout_seconds  │
                                  │  - std::stop_token        │
                                  └─────────────┬─────────────┘
                                                │
                                  ┌─────────────▼─────────────┐
                                  │    connection::stream     │
                                  │   query_builder::stream   │
                                  └─────────────┬─────────────┘
                                                │
                                  ┌─────────────▼─────────────┐
                                  │   RowStream / EntityStream│
                                  │   Single-pass iteration  │
                                  └───────┬───────────┬───────┘
                                          │           │
                     lazy row pull (next) │           │ on stop_token.stop_requested()
                                          │           │
                       ┌──────────────────▼─┐       ┌─▼──────────────────┐
                       │   IDataReader      │       │ statement::cancel()│
                       │ (cursor kept alive)│       │  (SQLCancel /      │
                       └────────────────────┘       │   sqlite3_interrupt│
                                                    │   PQcancel)        │
                                                    └─┬──────────────────┘
                                                      │
                                            ┌─────────▼──────────────┐
                                            │   OperationCancelled  │
                                            │   or driver error     │
                                            └────────────────────────┘
```

---

## 2. Streaming with `RowStream` & `EntityStream`

`IConnection::stream()` and `QueryBuilder::stream()` execute the query when called. They return move-only streams for single-pass consumption with range-based `for`. The reader stays alive while the loop consumes one row at a time. PostgreSQL and MySQL can buffer the complete result in the driver before the first iteration.

Keep the connection open until the stream is destroyed. When using a prepared query's `stream()` method, keep that prepared query alive too. Copy each current row or entity if it needs to survive the next advance. Use a standard container for pipelines that require `std::views`.

### 2.1 Raw SQL Streaming

```cpp
#include <cpplinq/cpplinq.hpp>

using namespace cpplinq;

ExecutionOptions options;
options.query_timeout_seconds = 30;

for (const auto& row : db.connection().stream(
         "SELECT id, name, balance FROM users ORDER BY id", {}, options)) {
    int64_t id = row.get_int64(0);
    std::string name = row.get_string(1);
    double balance = row.get_double(2);
    // Process the current row
}
```

### 2.2 Strongly-Typed LINQ Entity Streaming

```cpp
for (const auto& user : db.from(users_table)
                          .where(users_table["age"] >= 18)
                          .order_by(users_table["name"])
                          .stream(options)) {
    std::cout << "User: " << user.name << " (" << user.age << ")\n";
}
```

---

## 3. Cooperative Cancellation via `std::stop_token`

Pass a `std::stop_token` from `std::stop_source` in `ExecutionOptions` for cooperative cancellation.

The iterator checks the token before fetching the next row and throws `OperationCancelled` when it observes a stop request. A registered callback also asks the driver to cancel work in progress. A driver may report its own `DbException` if it interrupts an operation before the iterator observes the token.

```cpp
#include <stop_token>

std::stop_source stop_source;
ExecutionOptions options;
options.stop_token = stop_source.get_token();

try {
    for (const auto& user : db.from(users_table).stream(options)) {
        // Process row...
        if (user.name == "Stop Here") {
            stop_source.request_stop(); // Cooperative cancel
        }
    }
} catch (const cpplinq::OperationCancelled& ex) {
    std::cout << "Query safely cancelled: " << ex.what() << "\n";
}
```

---

## 4. Explicit Statement Cancellation

When application code owns an `IPreparedStatement`, it can request driver cancellation by calling `.cancel()`. The driver determines whether an active call can be interrupted and what threading rules apply. Keep the statement and connection alive while making the request. The base implementation throws `UnsupportedFeature`.

```cpp
auto stmt = conn->prepare("SELECT * FROM huge_table");

// On a worker or timer thread:
stmt->cancel();
```

---

## 5. Driver Capabilities & Info Introspection

`.info()` reports driver and server information. `.capabilities()` reports features advertised by the backend implementation. Server versions and driver settings can affect their behavior.

```cpp
const auto& caps = db.connection().capabilities();

if (!caps.cancel) {
    // Use an application-level stop policy for drivers without native cancellation
}

if (caps.returning_clause) {
    // Driver supports INSERT ... RETURNING
}

auto info = db.connection().info();
std::cout << "Connected to: " << info.dbms_name 
          << " v" << info.dbms_version 
          << " via " << info.driver_name << "\n";
```

### Capability Matrix

| Statement option | SQLite | PostgreSQL | MySQL / MariaDB | SQL Server, Oracle, Informix |
|---|---|---|---|---|
| Cancellation request | `sqlite3_interrupt` | `PQcancel` | `mysql_kill` | `SQLCancel` |
| Timeout setting | `sqlite3_busy_timeout` | `SET statement_timeout` | `SET max_execution_time` | `SQL_ATTR_QUERY_TIMEOUT` |

SQLite's busy timeout controls how long it retries on lock contention. PostgreSQL and MySQL set session options, so their settings can affect later statements on the same connection. The server or driver determines whether the requested setting is supported.
