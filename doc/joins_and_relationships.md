# Joins, Subqueries & CTEs Guide

`cpplinq` provides two- and three-table joins, subqueries, and Common Table Expressions (CTEs). Joined rows are mapped into C++ pairs or tuples stored in a `ChunkedList`.

---

## 1. 2-Table Joins

### 1.1 INNER JOIN
Joins two tables on a predicate, returning `ChunkedList<std::pair<Entity1, Entity2>>`:

```cpp
auto user_orders = db.from(users_table)
                     .join(orders_table).on(users_table["id"] == orders_table["user_id"])
                     .where(orders_table["amount"] > 100.0)
                     .order_by_desc(orders_table["amount"])
                     .to_list();

for (const auto& [user, order] : user_orders) {
    std::cout << user.name << " bought order #" << order.id << " ($" << order.amount << ")\n";
}
```

### 1.2 LEFT OUTER JOIN
Returns `ChunkedList<std::pair<Entity1, std::optional<Entity2>>>`. The mapper uses `std::nullopt` when all selected columns on the joined side are SQL `NULL`. Include a non-nullable column such as the joined table's primary key to distinguish a match.

```cpp
auto users_and_orders = db.from(users_table)
                          .left_join(orders_table).on(users_table["id"] == orders_table["user_id"])
                          .to_list();

for (const auto& [user, order_opt] : users_and_orders) {
    if (order_opt.has_value()) {
        std::cout << user.name << " has order: " << order_opt->amount << "\n";
    } else {
        std::cout << user.name << " has NO orders\n";
    }
}
```

---

## 2. Three-Table Joins

Add one more `.join()` or `.left_join()` to a two-table join. The result is a list of three-element tuples. Each left-joined entity uses `std::optional`.

```cpp
// 3-Table Join: User + Order + Account
auto full_records = db.from(users_table)
                      .join(orders_table).on(users_table["id"] == orders_table["user_id"])
                      .join(accounts_table).on(users_table["id"] == accounts_table["user_id"])
                      .where(accounts_table["currency"] == "USD")
                      .to_list();

for (const auto& [user, order, account] : full_records) {
    std::cout << user.name << " | Order: " << order.amount << " | Balance: " << account.balance << "\n";
}

// Mixed Left / Inner Joins:
auto user_orders_accounts = db.from(users_table)
                              .left_join(orders_table).on(users_table["id"] == orders_table["user_id"])
                              .join(accounts_table).on(users_table["id"] == accounts_table["user_id"])
                              .to_list();

for (const auto& [user, order_opt, account] : user_orders_accounts) {
    std::cout << user.name << " (Account: " << account.currency << ") - ";
    if (order_opt) std::cout << "Order: " << order_opt->amount << "\n";
    else std::cout << "No orders\n";
}
```

---

## 3. Subqueries

`cpplinq` supports correlated subqueries, `EXISTS`, `NOT EXISTS`, `IN (subquery)`, and scalar subqueries.

### 3.1 `EXISTS` & `NOT EXISTS`
```cpp
// Users who have at least one order
auto active_buyers = db.from(users_table)
                       .where(exists(
                           db.from(orders_table)
                             .where(orders_table["user_id"] == users_table["id"])
                       ))
                       .to_list();

// Users who have never placed an order
auto inactive_users = db.from(users_table)
                        .where(not_exists(
                            db.from(orders_table)
                              .where(orders_table["user_id"] == users_table["id"])
                        ))
                        .to_list();
```

### 3.2 `IN (subquery)` & `NOT IN (subquery)`
```cpp
// Users who purchased items with amount > 500
auto high_spenders = db.from(users_table)
                       .where(users_table["id"].in(
                           db.from(orders_table)
                             .where(orders_table["amount"] > 500.0)
                             .as_subquery(orders_table["user_id"])
                       ))
                       .to_list();
```

---

## 4. Common Table Expressions (CTEs: `WITH ... AS (...)`)

To select from a CTE, define a table schema with the CTE's name and attach the definition to the query.

```cpp
// 1. Define an intermediate subquery
auto high_value = db.from(orders_table).where(orders_table["amount"] > 100.0);

// 2. Reuse the order schema under the CTE name
auto high_value_orders = std::apply(
    [](auto... cols) { return table<Order>("high_value_orders", cols...); },
    orders_table.columns);

// 3. Attach the CTE and select from it
auto orders = db.from(high_value_orders)
                .with_cte("high_value_orders", high_value)
                .where(high_value_orders["amount"] > 500.0)
                .to_list();
```

### Generated SQL
```sql
WITH "high_value_orders" AS (
    SELECT "id", "user_id", "amount" 
    FROM "orders" 
    WHERE ("orders"."amount" > ?)
)
SELECT "id", "user_id", "amount"
FROM "high_value_orders"
WHERE ("high_value_orders"."amount" > ?)
```

### Chaining Multiple CTEs
Multiple CTEs can be attached sequentially to a single `QueryBuilder`:

```cpp
auto q1 = db.from(users_table).where(users_table["age"] >= 21);
auto eligible_users = std::apply(
    [](auto... cols) { return table<User>("eligible_users", cols...); },
    users_table.columns);
auto q2 = db.from(eligible_users).where(eligible_users["age"] >= 30);
auto older_users = std::apply(
    [](auto... cols) { return table<User>("older_users", cols...); },
    users_table.columns);

auto results = db.from(older_users)
                 .with_cte("eligible_users", q1)
                 .with_cte("older_users", q2)
                 .order_by(older_users["id"])
                 .to_list();
```

```sql
WITH "eligible_users" AS (SELECT "id", "name", "email", "age" FROM "users" WHERE ("users"."age" >= ?)),
     "older_users" AS (SELECT "id", "name", "email", "age" FROM "eligible_users" WHERE ("eligible_users"."age" >= ?))
SELECT "id", "name", "email", "age" FROM "older_users" ORDER BY "older_users"."id" ASC
```

The CTE definition copies the source table name, projected columns, `WHERE`, and `DISTINCT`. Parameters are bound in CTE definition order, followed by the outer query's parameters. Use `as_subquery(column)` to project one column explicitly.

On a `QueryBuilder`, `to_list()`, `first()`, `prepare()`, and the stream methods emit the CTE. Use raw SQL for CTEs in joins, set operations, scalar aggregates, and writes.

---

## 5. SQL Set Operations

Combine queries for the same C++ entity type and compatible column lists.

```cpp
auto q1 = db.from(users_table).where(users_table["age"] < 30);
auto q2 = db.from(users_table).where(users_table["age"] >= 30);

// UNION (distinct)
auto union_res = q1.union_with(q2).to_list();

// UNION ALL
auto all_res = q1.union_all(q2).to_list();

// INTERSECT
auto common_res = q1.intersect(q2).to_list();

// EXCEPT
auto diff_res = q1.except_from(q2).to_list();
```

Set operations retain each operand's table, column list, `WHERE`, and `DISTINCT`. Apply ordering and pagination to the combined builder. `except_from()` emits `EXCEPT`, so use raw SQL if the server expects a different operator.
