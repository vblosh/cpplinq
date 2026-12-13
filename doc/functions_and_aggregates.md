# SQL Functions, Aggregates & Window Functions

`cpplinq` provides SQL scalar functions, date and time expressions, aggregate query methods, `GROUP BY` and `HAVING` clauses, and window expressions.

---

## 1. Built-in Scalar Functions

The SQL generator uses the dialect's function mappings. For example, the length helper emits `LEN` on SQL Server and `LENGTH` on SQLite.

```cpp
// String Functions:
auto uppercase_name = upper(users_table["name"]) == "ALICE";
auto matching_email = lower(users_table["email"]) == "test@example.com";
auto long_name = length(users_table["name"]) >= 5;
auto matching_code = trim(users_table["code"]) == "ABC";
auto matching_area_code = substr(users_table["phone"], 1, 3) == "555";
auto display_name = coalesce(users_table["nickname"], users_table["name"]);

// Math Functions:
auto large_balance = abs_val(accounts_table["balance"]) > 1000.0;
auto matching_amount = round_val(orders_table["amount"]) == 150.0;
```

---

## 2. Date & Time Functions

The dialect supplies SQL for year, month, and day extraction, day arithmetic, and the current date and timestamp. SQLite uses `strftime` for extraction and `date` for day arithmetic, which returns a date without a time component.

```cpp
// Current timestamp / date:
auto now_expr = current_timestamp_val();
auto today_expr = current_date_val();

// Date extraction (Year, Month, Day):
auto aug_events = db.from(events_table)
                    .where(events_table["created_at"].year() == 2026 &&
                           events_table["created_at"].month() == 8)
                    .to_list();

auto day_events = db.from(events_table)
                    .where(events_table["created_at"].day() == 16)
                    .to_list();

// Date arithmetic:
auto within_retention = db.from(events_table)
                          .where(events_table["created_at"].add_days(7) >= current_date_val())
                          .to_list();
```

---

## 3. Aggregates, GROUP BY & HAVING

### 3.1 Aggregations
```cpp
// Overall table aggregates:
size_t total_users    = db.from(users_table).count();
size_t distinct_names = db.from(users_table).count_distinct(users_table["name"]);
auto avg_salary       = db.from(employees_table).avg(employees_table["salary"]);
auto max_salary       = db.from(employees_table).max_val(employees_table["salary"]);
auto min_salary       = db.from(employees_table).min_val(employees_table["salary"]);
auto total_budget     = db.from(employees_table).sum(employees_table["salary"]);
```

### 3.2 GROUP BY & HAVING

`group_by()` and `having()` add clauses to the query. `avg()` and the other aggregate terminals execute their own queries. For a grouped projection with an aggregate predicate, use raw SQL. The regular `to_list()` path selects every mapped column.

```cpp
auto stmt = db.connection().prepare(
    "SELECT department, AVG(salary) FROM employees "
    "GROUP BY department HAVING AVG(salary) > ? ORDER BY department");
stmt->bind(0, 75000.0);
auto reader = stmt->execute_query();
while (reader->next()) {
    std::cout << reader->get_string(0) << ": " << reader->get_double(1) << "\n";
}
```

---

## 4. Window Functions

`cpplinq` provides a fluent syntax for SQL window functions with `OVER (PARTITION BY ... ORDER BY ...)`:

```cpp
// ROW_NUMBER() OVER (PARTITION BY department ORDER BY salary DESC)
auto rn_expr = row_number().over()
                           .partition_by(employees_table["department"])
                           .order_by(employees_table["salary"].desc());

// RANK() and DENSE_RANK()
auto rank_expr = rank().over().order_by(employees_table["salary"].desc());
auto dense_rank_expr = dense_rank().over().order_by(employees_table["salary"].desc());

// Aggregate Window Functions:
auto sum_dept = sum_over(employees_table["salary"]).over()
                                                   .partition_by(employees_table["department"]);

auto avg_dept = avg_over(employees_table["salary"]).over()
                                                   .partition_by(employees_table["department"]);

auto count_dept = count_over().over()
                              .partition_by(employees_table["department"]);
```
