# `cpplinq` Architecture & Design

`cpplinq` is an expressive, type-safe LINQ-to-SQL style database access library built for modern C++ (C++20). It decouples query specification, SQL code generation, and database execution into distinct, composable layers.

```
┌─────────────────────────────────────────────────────────────┐
│                       User Entity & Schema                  │
│               struct User { ... }; table<User>(...)         │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│                    Type-Safe Expression AST                 │
│         users["age"] > 18 && users["name"].like("A%")       │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│             QueryBuilder & SetOp / Joined Builder           │
│   .where(...) .order_by(...) .join(...).on(...)              │
│              .with_cte() on QueryBuilder                    │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│                       SqlGenerator                          │
│               Translates AST to Parameterized SQL           │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│                        SQL Dialects                         │
│  SQLite, PostgreSQL, MySQL/MariaDB, SQL Server, Oracle,      │
│  Informix                                                   │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│                       Driver Layer                          │
│          IConnection / IPreparedStatement / IDataReader     │
└──────────────────────────────┬──────────────────────────────┘
                               │
┌──────────────────────────────▼──────────────────────────────┐
│                       RowMapper                             │
│              Positional mapping via member pointers         │
└─────────────────────────────────────────────────────────────┘
```

---

## 1. Core Layers

### 1.1 Compile-Time Schema Mapping
- **`ColumnDef<Entity, FieldType>`** holds a member pointer and the flags set by constraint tags such as `primary_key` and `not_null`.
- **`TableDef<Entity, ColumnDefs...>`** stores the table name and a tuple of columns. Table and column names are borrowed string views. `table["col_name"]` builds a column reference from the supplied name without validating it against the tuple.
- **`SqlType` and type traits** map C++ field types to the library's SQL types. The dialect determines the SQL spelling for each type.

### 1.2 Expression Tree AST Engine
The overloaded C++ operators build an `ExprNode` variant. `Expr::node` is public and mutable, and composite nodes can share child nodes through `std::shared_ptr`.

The variant includes the following node types.

- Column references (`ColumnRef`)
- Literals (`Literal`, holding a `SqlValue`) and reusable parameters (`ParamPlaceholder`)
- Binary comparisons and logical gates (`BinaryExpr`, `LogicExpr`)
- Unary predicates (`UnaryExpr` with `UnaryOp::Not`, `IsNull`, or `IsNotNull`)
- Pattern matching (`LikeExpr`)
- Range testing (`BetweenExpr`)
- Set inclusion (`InListExpr`, `InSubqueryExpr`)
- Scalar & math functions (`FunctionExpr`)
- Cross-dialect Date/Time operations (`ExtractExpr`, `DateAddExpr`, `CurrentTimestampExpr`, `CurrentDateExpr`)
- Subqueries (`ExistsExpr`, `SubqueryExpr`)
- Window functions (`WindowExpr`)

### 1.3 Dialect Abstraction & SQL Generator
- **`ISqlDialect`**: Encapsulates database-specific syntax differences:
  - Identifier quoting (`"table"` for SQLite/Postgres vs `[table]` for MSSQL vs `` `table` `` for MySQL)
  - Parameter placeholders. All built-in dialects emit `?`. The native PostgreSQL prepared-statement driver converts them to `$1`, `$2`, and so on.
  - Auto-increment identity generation (`AUTOINCREMENT`, `SERIAL`, `IDENTITY(1,1)`, `AUTO_INCREMENT`)
  - Generated key retrieval (`RETURNING` on SQLite and PostgreSQL, `OUTPUT INSERTED` on SQL Server, and a separate `LAST_INSERT_ID()` query on MySQL)
  - Pagination (`LIMIT...OFFSET` vs `OFFSET...FETCH NEXT`)
  - Upsert syntax (`INSERT ON CONFLICT DO UPDATE` vs `MERGE INTO` vs `ON DUPLICATE KEY UPDATE`)
  - Date & time functions (`strftime`, `EXTRACT`, `DATEADD`, `DATE_ADD`)
- **`SqlGenerator`** walks the expression AST using `std::visit` and produces SQL with a separate vector of bound values. Raw SQL fragments such as `JoinClause::join_type` must come from trusted code.

### 1.4 Database Driver Abstraction
- **`IConnection`**: Abstract connection interface managing transactions and statement preparation.
- **`IPreparedStatement`**: Handles type-erased parameter binding (`bind(index, BoundValue)`).
- **`IDataReader`**: Cursor-based result reader providing type-safe column extraction (`get_string`, `get_int64`, `get_double`, `is_null`, etc.).

### 1.5 Row Mapper
- **`RowMapper<Entity, ColumnDefs...>`** assigns cursor columns by position through member pointers. Each field read uses the driver reader interface. Owning fields such as strings and blobs can copy or allocate.
- **Join builders** assemble pairs or tuples from per-entity mappers. Left joins use an optional entity for each nullable side.

### 1.6 Thread-Safe Connection Pool
- **`ConnectionPool<Backend>`** leases connections through `PooledConnection`. Both synchronous and coroutine acquisition support a wait timeout. The pool checks `is_open()` when a lease is returned and discards closed connections. See the [pooling guide](connection_pool.md) and [asynchronous operations](async_operations.md).
