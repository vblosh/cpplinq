# Data Modifications, Transactions & Connection Pooling

`cpplinq` provides high-performance data modification capabilities, cross-dialect UPSERT support, RAII transaction management, and a thread-safe connection pool.

---

## 1. Inserting Data

### 1.1 Single Insert
`insert()` returns the generated integer ID when the table maps an auto-increment column and the driver retrieves its value. SQLite and PostgreSQL use `RETURNING`, and SQL Server uses `OUTPUT INSERTED`. The return value is zero when no generated ID is available.

```cpp
int64_t new_id = db.insert(users_table, User{0, "Alice", "alice@example.com", 30});
```

### 1.2 Batch Insert (`insert_many`)
Inserts a collection of entities in one transaction. Drivers with batch support use their batch path, and other drivers reuse a prepared insert for each row. The chunk size applies to the batch path.

```cpp
std::vector<User> batch = {
    {0, "Bob",   "bob@example.com",   25},
    {0, "Carol", "carol@example.com", 28},
    {0, "Dave",  "dave@example.com",  32}
};

// Use a batch size of 50 when the driver supports batching
db.insert_many(users_table, batch, 50);
```

The input entities keep their original field values, including generated ID fields. Use `insert()` when you need each generated ID.

---

## 2. Bulk & Batch Operations

### 2.1 Batch Update by Primary Key (`update_many`)
Updates non-key fields on a table with a single primary-key column.

```cpp
auto existing_users = db.from(users_table).where(users_table["age"] < 65).to_list().to_vector();
for (auto& u : existing_users) {
    u.age += 1;
}
size_t updated_count = db.update_many(users_table, existing_users, 50);
```

### 2.2 Batch Delete by Primary Keys (`delete_many`)
Deletes matching rows on a table with a single primary-key column. Supply the key values in a vector.

```cpp
std::vector<int> user_ids = {1, 2, 3, 4, 5};
size_t deleted_count = db.delete_many(users_table, user_ids, 50);
```

### 2.3 Batch Upsert (`upsert_many`)
Atomically upserts a batch of entities in a transaction:

```cpp
std::vector<Account> upsert_batch = {
    Account{"user_0", "user0_new@example.com", 150},
    Account{"user_new", "new@example.com", 100}
};
db.upsert_many(accounts_table, upsert_batch);
```

### 2.4 Fast Table Truncate (`truncate`)
Clears all table rows quickly using `TRUNCATE TABLE` (with transparent `DELETE FROM` fallback):

```cpp
db.truncate(users_table);
```

---

## 3. Cross-Dialect UPSERT (`INSERT ON CONFLICT / MERGE`)

The dialect chooses the SQL for an insert-or-update operation.

- **SQLite**: `INSERT INTO ... ON CONFLICT (cols) DO UPDATE SET ...`
- **PostgreSQL**: `INSERT INTO ... ON CONFLICT (cols) DO UPDATE SET ...`
- **Microsoft SQL Server**: `MERGE INTO ... USING (VALUES ...) ON ... WHEN MATCHED THEN UPDATE ... WHEN NOT MATCHED THEN INSERT ...`
- **MySQL / MariaDB**: `INSERT INTO ... VALUES (...) ON DUPLICATE KEY UPDATE ...`
- **Oracle and Informix** use dialect-specific `MERGE INTO` statements.

Pass conflict and update columns as lists of column names. For a composite conflict key, list all key columns explicitly.

```cpp
Account account{"alice", "alice.new@example.com", 150};

// If the username exists, update email and points
db.upsert(
    accounts_table,
    account,
    {"username"},
    {"email", "points"}
);
```

---

## 4. Updating & Removing via Query

### 4.1 Updating Data
Execute parameterized `UPDATE` statements on matching rows:

```cpp
size_t updated = db.from(users_table)
                   .where(users_table["id"] == 1)
                   .update({
                       users_table["email"] = "alice.verified@example.com",
                       users_table["age"]   = 31
                   });
```

### 4.2 Deleting Data
Execute parameterized `DELETE` statements on matching rows:

```cpp
size_t deleted = db.from(users_table)
                   .where(users_table["age"] < 18)
                   .remove();
```

---

## 5. RAII Transactions

`Transaction` starts a database transaction. If the guard leaves scope before a successful commit, it attempts to roll back.

```cpp
{
    auto txn = db.begin_transaction();

    db.insert(users_table, User{0, "Eve", "eve@example.com", 29});
    db.from(accounts_table)
      .where(accounts_table["username"] == "eve")
      .update({accounts_table["points"] = 1000});

    txn.commit();
}
```

---

## 6. Thread-Safe Connection Pool

`ConnectionPool<Backend>` provides robust connection leasing and recycling for multi-threaded applications:

```cpp
#include <cpplinq/driver/connection_pool.h>

PoolConfig config;
config.min_connections = 2;
config.max_connections = 10;
config.acquire_timeout = std::chrono::seconds(5);
auto pool = ConnectionPool<sqlite>::create("app.db", config);

{
    auto conn = pool->acquire();
    auto db = conn.get_context();
    db.ensure_table(users_table);
    auto users = db.from(users_table).to_list();
}

// Pool Metrics:
std::cout << "Active: " << pool->active_count() << ", Idle: " << pool->idle_count() << "\n";
```

Use a file path for SQLite when leases need to share the same database. Each connection opened with `":memory:"` gets its own database.
