# cpplinq — Type-Safe LINQ-to-SQL for Modern C++ (C++20)

`cpplinq` is a database query and object-relational mapping library for C++20 inspired by .NET's LINQ to SQL and Entity Framework Core. It provides operator-built query expressions, member-pointer row mapping, cross-dialect SQL generation, and connection pooling.

---

## ✨ Features

- 🛡️ **Expression AST** builds SQL predicates from overloaded C++ operators. The database validates schema references and SQL at execution time.
- ⚡ **Struct Mapping** maps database records into plain C++ structs, pairs, and tuples using member pointers.
- 💎 **Cross-Database Data Types** include `SqlNumeric`, `SqlDate`, `SqlTime`, `SqlTimestamp`, `SqlInterval`, `SqlGuid`, wide strings, byte vectors, and optional fields. Storage and conversions depend on the driver.
- 🔗 **Multi-Table Joins & Relationships** support `INNER JOIN` and `LEFT JOIN` across two or three tables, with optional entities on the nullable side.
- 🧱 **Common Table Expressions (CTEs)**: Fluent `WITH cte AS (...) SELECT ...` queries via `.with_cte()`.
- 🪟 **Window Functions**: `ROW_NUMBER()`, `RANK()`, `DENSE_RANK()`, and aggregate window functions (`SUM/AVG/COUNT OVER`) with `.over().partition_by(...).order_by(...)`.
- 📅 **Cross-Dialect Date & Time Functions** include `current_timestamp_val()`, `current_date_val()`, `col.year()`, `col.month()`, `col.day()`, and `col.add_days()`.
- 🔍 **Subqueries & Predicates**: `EXISTS`, `NOT EXISTS`, `IN (subquery)`, `LIKE`, `BETWEEN`, `IN (list)`, and scalar subqueries.
- 🔄 **Cross-Dialect UPSERT & Bulk Operations** include `upsert`, `upsert_many`, `insert_many`, `update_many`, and `delete_many`. Batch paths depend on the driver.
- 🔀 **SQL Set Operations**: `union_with` (`UNION`), `union_all` (`UNION ALL`), `intersect` (`INTERSECT`), and `except_from` (`EXCEPT`).
- 🏊 **Thread-Safe Connection Pool** provides RAII leases, synchronous wait timeouts, and coroutine acquisition through `acquire_async()`.
- 📊 **Full Aggregations & Grouping**: `count()`, `count_distinct()`, `sum()`, `avg()`, `min_val()`, `max_val()`, `group_by()`, and `having()`.
- 💾 **Multi-Database Support**:
  - **SQLite** (built-in amalgamation, in-memory & file databases)
  - **PostgreSQL** (native libpq driver with parameter binding and `RETURNING`)
  - **MySQL / MariaDB** (native client driver with backtick quoting `` `table` ``, `ON DUPLICATE KEY UPDATE`, `LAST_INSERT_ID()`)
  - **Microsoft SQL Server** (ODBC driver with `[brackets]`, `OUTPUT INSERTED`, `OFFSET...FETCH`)
  - **Oracle Database** (native ODBC driver with double-quote identifiers `"table"`, ANSI `OFFSET...FETCH`, `MERGE INTO`, `NUMTODSINTERVAL`)
  - **IBM Informix** (native ODBC driver with double-quote identifiers `"table"`, `SERIAL`, Informix `MERGE`, `UNITS DAY`)

---

## 📚 Documentation

Detailed documentation is available in the [`doc/`](doc/) directory:

- [**Architecture & Design**](doc/architecture.md) — Internal design, AST engine, dialect system, driver layer, and connection pooling.
- [**Querying & Filtering Guide**](doc/query_guide.md) — Where filters, boolean logic, ranges (`BETWEEN`), patterns (`LIKE`), lists (`IN`), sorting (`ORDER BY`), and paging (`LIMIT`/`OFFSET`).
- [**Row Materialization & Memory Management**](doc/materialization.md) — `.to_list()`, in-place mapping into `ChunkedList`, `.first()`, `.count()`, and `.stream()`.
- [**Joins, Subqueries & CTEs**](doc/joins_and_relationships.md) — 2-table & 3-table joins, tuple mapping, correlated subqueries, `EXISTS`, and Common Table Expressions.
- [**Functions, Aggregates & Window Functions**](doc/functions_and_aggregates.md) — Scalar SQL functions, date/time operations, `GROUP BY`/`HAVING`, and window functions (`ROW_NUMBER`, `RANK`, etc.).
- [**Data Modifications & Transactions**](doc/data_modifications.md) — `insert`, `insert_many`, `update`, `remove`, `upsert`, RAII `Transaction`, and `ConnectionPool`.
- [**Connection Pooling Guide**](doc/connection_pool.md) — Thread-safe `ConnectionPool<Backend>`, RAII `PooledConnection` leasing, timeouts, metrics, and multi-threading.
- [**Streaming & Cancellation Guide**](doc/streaming_and_cancellation.md) — Single-pass iteration, timeouts, cooperative `std::stop_token` cancellation, and driver capabilities.
- [**Asynchronous Operations**](doc/async_operations.md) — C++20 coroutine tasks, executors, pool acquisition, and chunked streaming.
- [**Raw SQL Queries & Direct Execution**](doc/raw_sql.md) — Parameterless direct execution, prepared statements, positional parameter binding, cursor readers, batch inserts, and streaming.
- [**Dialects & Drivers**](doc/dialects_and_drivers.md) — Connecting to SQLite, PostgreSQL, MySQL / MariaDB, Microsoft SQL Server, Oracle Database, IBM Informix, ODBC DSN setup, and CI workflows.
- [**Manual Testing & Building Guide**](doc/manual_testing.md) — Building, testing, sanitizer flags (ASan/UBSan), Docker compose database orchestration, and WSL workflows.

---

## 🚀 Quick Start Example

```cpp
#include <iostream>
#include <string>
#include <optional>
#include <cpplinq/cpplinq.hpp>

using namespace cpplinq;

// 1. Define Entity Structs
struct User {
    int id = 0;
    std::string name;
    std::optional<std::string> email;
    int age = 0;
};

struct Order {
    int id = 0;
    int user_id = 0;
    double amount = 0.0;
};

// 2. Define Table Schemas
inline const auto users_table = table<User>(
    "users",
    column("id",    &User::id,    primary_key, auto_increment),
    column("name",  &User::name,  not_null),
    column("email", &User::email),
    column("age",   &User::age,   not_null)
);

inline const auto orders_table = table<Order>(
    "orders",
    column("id",      &Order::id,      primary_key, auto_increment),
    column("user_id", &Order::user_id, not_null),
    column("amount",  &Order::amount,  not_null)
);

int main() {
    // 3. Connect to Database (SQLite / PostgreSQL / MySQL / MSSQL / Oracle / Informix)
    auto db = cpplinq::connect<cpplinq::sqlite>(":memory:");

    db.ensure_table(users_table);
    db.ensure_table(orders_table);

    // 4. Insert records
    int64_t alice_id = db.insert(users_table, User{0, "Alice", "alice@example.com", 30});
    int64_t bob_id   = db.insert(users_table, User{0, "Bob",   std::nullopt,        25});
    db.insert(orders_table, Order{0, static_cast<int>(alice_id), 199.99});

    // 5. Query with filters and sorting
    auto adults = db.from(users_table)
                    .where(users_table["age"] >= 25 && users_table["email"].is_not_null())
                    .order_by_desc(users_table["age"])
                    .to_list();

    // 6. Multi-Table INNER JOIN (returns ChunkedList<std::pair<User, Order>>)
    auto user_orders = db.from(users_table)
                         .join(orders_table).on(users_table["id"] == orders_table["user_id"])
                         .where(orders_table["amount"] > 100.0)
                         .to_list();

    for (const auto& [user, order] : user_orders) {
        std::cout << user.name << " bought Order #" << order.id << " ($" << order.amount << ")\n";
    }

    // 7. Subquery with EXISTS
    auto buyers = db.from(users_table)
                    .where(exists(
                        db.from(orders_table)
                          .where(orders_table["user_id"] == users_table["id"])
                    ))
                    .to_list();

    // 8. Cross-Dialect UPSERT
    db.upsert(
        users_table,
        User{static_cast<int>(alice_id), "Alice Smith", "alice.smith@example.com", 31},
        {"id"},
        {"name", "email", "age"}
    );

    // 9. RAII Transaction Guard
    {
        auto txn = db.begin_transaction();
        db.insert(users_table, User{0, "Charlie", "charlie@test.com", 22});
        txn.commit(); // Automatically rolls back if an exception occurs before commit()
    }

    return 0;
}
```

---

## 🛠️ Building & Running Tests

### Prerequisites
- C++20 compliant compiler (MSVC 2022 v17.4+, GCC 11+, Clang 13+)
- CMake 3.20+

### Build
```bash
# Configure with all backends, tests, and examples
cmake -B build -DCPPLINQ_BUILD_TESTS=ON -DCPPLINQ_BUILD_EXAMPLES=ON -DCPPLINQ_ENABLE_SQLITE=ON -DCPPLINQ_ENABLE_POSTGRES=ON -DCPPLINQ_ENABLE_MYSQL=ON -DCPPLINQ_ENABLE_MSSQL=ON -DCPPLINQ_ENABLE_ORACLE=ON -DCPPLINQ_ENABLE_INFORMIX=ON

# Build in Release mode
cmake --build build --config Release --parallel
```

### Run Test Suite
```bash
# Run all test suites
ctest --test-dir build --output-on-failure -C Release
```

For live database configuration and per-backend runners, see the [manual testing guide](doc/manual_testing.md).

| Suite Executable | Description |
|---|---|
| `test_expression` | AST construction, boolean operators, date/time AST, window function AST |
| `test_query_builder` | Dialect-aware SQL generator (SELECT, INSERT, CTEs, Joins, Windows, UPSERT, Set Ops) |
| `test_oracle_query_builder` | Oracle dialect-specific query generator and ANSI pagination unit tests |
| `test_informix_query_builder` | IBM Informix dialect-specific query generator unit tests |
| `test_row_mapper` | Struct and tuple row materialization, optional NULL handling |
| `test_chunked_buffer` | Chunked storage, iterator behavior, and vector conversion |
| `test_sqlite_integration` | End-to-end SQLite in-memory integration testing (CRUD, joins, CTEs, subqueries) |
| `test_connection_pool` | Multi-threaded connection leasing, timeouts, recycling (8 threads, 200 ops) |
| `test_streaming` | Single-pass row and entity streams, timeouts, and cooperative `stop_token` cancellation |
| `test_async_operations` | Coroutine queries, pool acquisition, and chunked streaming |
| `test_postgres_integration` | Live PostgreSQL integration test suite |
| `test_mysql_integration` | Live MySQL / MariaDB integration test suite |
| `test_mssql_integration` | Live Microsoft SQL Server integration test suite |
| `test_oracle_integration` | Live Oracle Database integration test suite |
| `test_informix_integration` | Live IBM Informix integration test suite |

---

## 📄 License
This project is licensed under the [MIT License](LICENSE).
