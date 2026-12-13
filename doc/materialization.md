# Row Materialization & Memory Management Guide

`cpplinq` maps database rows into C++ structs, pairs, and tuples through member pointers declared in a table schema. The mapper reads each field through the driver interface. Driver conversions and owning fields such as strings and blobs can copy or allocate.

---

## 1. Overview of Materialization

Query construction is deferred. Filtering, joining, and sorting describe the query. A terminal method such as `to_list()` or `stream()` executes it.

```
                  ┌───────────────────────────────┐
                  │    QueryBuilder AST & SQL     │
                  └──────────────┬────────────────┘
                                 │
                         execute_query()
                                 │
                                 ▼
                  ┌───────────────────────────────┐
                  │   IDataReader Driver Cursor   │
                  └──────────────┬────────────────┘
                                 │
                  ┌──────────────▼────────────────┐
                  │   RowMapper<Entity, Cols...>  │
                  └──────────────┬────────────────┘
                                 │
        ┌────────────────────────┼────────────────────────┐
        ▼                        ▼                        ▼
    .to_list()                .first()                .stream()
(ChunkedList)             (Single std::optional)   (Single-pass iteration)
```

---

## 2. Materialization Methods

### 2.1 `.to_list()` — In-Place Row Materialization

Executes the query and materializes database rows into a `cpplinq::ChunkedList<Entity, 64>`.

```cpp
auto users = db.from(users_table)
               .where(users_table["age"] >= 18)
               .order_by(users_table["name"])
               .to_list();
```

#### In-Place Mapping

1. As the cursor advances, `list.emplace_back()` constructs each entity directly in a chunk of 64 elements.
2. `RowMapper::map_row(*reader, entity_ref)` writes the fields into that entity. For example, an owning `std::string` gets its own copy of the text.
3. Growth adds chunks while leaving existing entities in place. Moving the list transfers ownership of the chunks.

```cpp
// Direct usage of ChunkedList as a rich container:
for (const auto& user : users) {
    std::cout << user.name << "\n";
}

// Full Random-Access and Indexing:
User& first_user = users[0];
User& checked_user = users.at(1);

// Sort the materialized entities:
std::sort(users.begin(), users.end(), [](const auto& a, const auto& b) {
    return a.age < b.age;
});

// Move the entities into a contiguous vector and clear users:
std::vector<User> vec = std::move(users).to_vector();
```

---

### 2.2 `.first()` — Single-Element Materialization

`QueryBuilder::first()` sets the builder's limit to 1, calls `to_list()`, and moves the first entity into a `std::optional<Entity>` when a row exists.

```cpp
std::optional<User> user = db.from(users_table)
                             .where(users_table["email"] == "alice@example.com")
                             .first();

if (user.has_value()) {
    std::cout << "Found user: " << user->name << " (ID: " << user->id << ")\n";
} else {
    std::cout << "User not found\n";
}
```

The dialect determines the SQL for the limit. Set a new limit explicitly before reusing the builder for a larger result.

---

### 2.3 `.count()` — Scalar Count Materialization

On a single-table `QueryBuilder`, `count()` executes a separate `SELECT COUNT(*)` using the table and its `WHERE` clause. This counts matching rows before pagination.

```cpp
size_t active_user_count = db.from(users_table)
                             .where(users_table["age"] >= 21)
                             .count();
```

---

### 2.4 `.stream(ExecutionOptions options = {})` — Single-Pass Iteration

`stream()` executes the query and returns a move-only `EntityStream`. A range-based `for` reads and maps one entity per iteration. The driver may already have buffered results.

```cpp
cpplinq::ExecutionOptions options;
options.query_timeout_seconds = 30;

for (const User& user : db.from(users_table)
                           .where(users_table["age"] >= 21)
                           .stream(options)) {
    // Process one user at a time
    std::cout << "User: " << user.name << ", Age: " << user.age << "\n";
}
```

The loop variable refers to the current entity. Copy it to retain it after advancing. Keep the table definition and its connection alive until the stream is destroyed. For standard range adaptors, copy the required entities into a standard container first. See [streaming and cancellation](streaming_and_cancellation.md) for driver behavior.

---

## 3. Multi-Table Join & Outer Join Materialization

When joining tables, `cpplinq` inspects join types at compile time and materializes appropriate compound types directly inside `ChunkedList`:

### Inner Joins $\to$ `ChunkedList<std::pair<E1, E2>>` / `ChunkedList<std::tuple<E1, E2, E3>>`
```cpp
// 2 Tables Inner Join
cpplinq::ChunkedList<std::pair<User, Order>> pairs = 
    db.from(users_table)
      .join(orders_table).on(users_table["id"] == orders_table["user_id"])
      .to_list();

// 3 Tables Inner Join
cpplinq::ChunkedList<std::tuple<User, Order, Account>> triplets = 
    db.from(users_table)
      .join(orders_table).on(users_table["id"] == orders_table["user_id"])
      .join(accounts_table).on(users_table["name"] == accounts_table["username"])
      .to_list();
```

### Left Outer Joins $\to$ `ChunkedList<std::pair<E1, std::optional<E2>>>`
The right-hand entity is optional. The mapper uses `std::nullopt` when every selected right-hand column is SQL `NULL`. Include a non-nullable column such as the primary key to distinguish a match.

```cpp
auto results = db.from(users_table)
                 .left_join(orders_table).on(users_table["id"] == orders_table["user_id"])
                 .to_list();

for (const auto& [user, order_opt] : results) {
    if (order_opt.has_value()) {
        std::cout << user.name << " bought order #" << order_opt->id << "\n";
    } else {
        std::cout << user.name << " has no orders.\n";
    }
}
```

---

## 4. Compile-Time `RowMapper` Architecture

[`RowMapper<Entity, ColumnDefs...>`](../include/cpplinq/mapping/row_mapper.h) uses member pointers and `std::index_sequence` to map fields by column position. Joined queries supply a starting column offset for each entity. The type of each field selects the virtual `IDataReader` accessor. For a SQL `NULL` the mapper resets an optional field and leaves other fields at their existing value.

### Supported Data Types & Conversions:
| C++ Type | SQL / ODBC Mapping | Description / Cross-Dialect Handling |
|---|---|---|
| `int`, `int32_t`, `int64_t`, `int16_t`, `int8_t` | `INTEGER`, `BIGINT`, `SMALLINT`, `TINYINT` | Signed integral types |
| `uint32_t`, `uint64_t`, `uint16_t`, `uint8_t` | `INTEGER`, `BIGINT UNSIGNED`, `NUMERIC(20,0)` | Unsigned integrals with transparent fallback across databases |
| `double`, `float` | `DOUBLE PRECISION`, `FLOAT`, `REAL` | IEEE-754 floating-point numbers |
| `bool` | `BOOLEAN`, `BIT`, `INTEGER` | Truth values (native boolean / bit / int flags) |
| `std::string` | `VARCHAR`, `TEXT`, `NVARCHAR` | UTF-8 string data |
| `std::wstring` | `NVARCHAR`, `TEXT`, `VARCHAR` | Wide text converted by the driver |
| `std::vector<uint8_t>` | `BLOB`, `BYTEA`, `VARBINARY(MAX)` | Raw binary byte storage |
| `cpplinq::SqlNumeric` | `NUMERIC(p, s)`, `DECIMAL(p, s)` | Exact-precision fixed-point decimal arithmetic |
| `cpplinq::SqlDate` | `DATE` | Gregorian calendar date (`YYYY-MM-DD`) |
| `cpplinq::SqlTime` | `TIME` | Wall-clock time (`HH:MM:SS`) |
| `cpplinq::SqlTimestamp`, `std::chrono::system_clock::time_point` | `TIMESTAMP`, `DATETIME`, `DATETIME2` | Date and time instant (`YYYY-MM-DD HH:MM:SS.ffffff`) |
| `cpplinq::SqlInterval`, `std::chrono::duration` | `INTERVAL`, `VARCHAR` | Time interval / duration (`D HH:MM:SS`) |
| `cpplinq::SqlGuid` | `UUID`, `UNIQUEIDENTIFIER`, `VARCHAR(36)` | Standard 128-bit RFC 4122 UUID / GUID |
| `std::optional<T>` | `NULL` | Nullable representation for any of the above types |

---

## 5. Comparison Matrix of Materialization Methods

| Method | Return type | Result storage |
|---|---|---|
| `.to_list()` | `ChunkedList<Entity, 64>` | Entities mapped in place in allocated chunks |
| `list.to_vector()` | `std::vector<Entity>` | Contiguous storage. A const list copies its elements, a mutable list moves them, and the rvalue overload also clears the original list. |
| `.first()` | `std::optional<Entity>` | On `QueryBuilder`, an entity moved from a one-row list |
| `.count()` | `size_t` | A scalar count from a single-table query |
| `.stream()` | `EntityStream` | One current entity per iterator, plus driver-owned reader storage |
