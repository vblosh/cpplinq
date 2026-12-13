#include <gtest/gtest.h>
#include "cpplinq/cpplinq.hpp"
#include <string>
#include <vector>
#include <optional>
#include <chrono>
#include <stop_token>
#include <atomic>

using namespace cpplinq;

namespace {

struct AsyncUser {
    int64_t id = 0;
    std::string name;
    int age = 0;
    double score = 0.0;
};

inline const auto async_users_table = table<AsyncUser>(
    "async_users",
    column("id", &AsyncUser::id, primary_key, auto_increment),
    column("name", &AsyncUser::name, not_null),
    column("age", &AsyncUser::age, not_null),
    column("score", &AsyncUser::score, not_null)
);

struct AsyncOrder {
    int64_t id = 0;
    int64_t user_id = 0;
    std::string product;
    double amount = 0.0;
};

inline const auto async_orders_table = table<AsyncOrder>(
    "async_orders",
    column("id", &AsyncOrder::id, primary_key, auto_increment),
    column("user_id", &AsyncOrder::user_id, not_null),
    column("product", &AsyncOrder::product, not_null),
    column("amount", &AsyncOrder::amount, not_null)
);

struct AsyncDetail {
    int64_t id = 0;
    int64_t order_id = 0;
    std::string note;
};

inline const auto async_details_table = table<AsyncDetail>(
    "async_details",
    column("id", &AsyncDetail::id, primary_key, auto_increment),
    column("order_id", &AsyncDetail::order_id, not_null),
    column("note", &AsyncDetail::note, not_null)
);

} // namespace

// 1. Basic CRUD and Query Terminal Operations
TEST(AsyncOperationsTest, BasicCrudAndQueries) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        int64_t id1 = co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 95.5});
        int64_t id2 = co_await db.insert_async(async_users_table, AsyncUser{0, "Bob", 25, 82.0});
        int64_t id3 = co_await db.insert_async(async_users_table, AsyncUser{0, "Charlie", 35, 88.0});

        EXPECT_GT(id1, 0);
        EXPECT_GT(id2, 0);
        EXPECT_GT(id3, 0);

        // Count async
        size_t total = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(total, 3u);

        // to_list_async with filtering and sorting
        auto results = co_await db.from(async_users_table)
                                  .where(async_users_table["age"] >= 30)
                                  .order_by_desc(async_users_table["score"])
                                  .to_list_async();

        EXPECT_EQ(results.size(), 2u);
        EXPECT_EQ(results[0].name, "Alice");
        EXPECT_EQ(results[1].name, "Charlie");

        // first_async
        auto alice = co_await db.from(async_users_table)
                                .where(async_users_table["name"] == "Alice")
                                .first_async();
        EXPECT_TRUE(alice.has_value());
        EXPECT_EQ(alice->age, 30);

        // first_async not found
        auto none = co_await db.from(async_users_table)
                               .where(async_users_table["name"] == "Nonexistent")
                               .first_async();
        EXPECT_FALSE(none.has_value());
    }());
}

// 2. Aggregations Async
TEST(AsyncOperationsTest, AggregationsAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 100.0});
        co_await db.insert_async(async_users_table, AsyncUser{0, "Bob", 20, 80.0});
        co_await db.insert_async(async_users_table, AsyncUser{0, "Charlie", 40, 90.0});

        // avg_async
        auto avg_score = co_await db.from(async_users_table).avg_async(async_users_table["score"]);
        EXPECT_TRUE(avg_score.has_value());
        EXPECT_NEAR(*avg_score, 90.0, 0.001);

        // sum_async
        auto sum_score = co_await db.from(async_users_table).sum_async(async_users_table["score"]);
        EXPECT_TRUE(sum_score.has_value());
        EXPECT_NEAR(*sum_score, 270.0, 0.001);

        // min_val_async
        auto min_age = co_await db.from(async_users_table).min_val_async(async_users_table["age"]);
        EXPECT_TRUE(min_age.has_value());
        EXPECT_NEAR(*min_age, 20.0, 0.001);

        // max_val_async
        auto max_age = co_await db.from(async_users_table).max_val_async(async_users_table["age"]);
        EXPECT_TRUE(max_age.has_value());
        EXPECT_NEAR(*max_age, 40.0, 0.001);

        // count_distinct_async
        auto distinct_scores = co_await db.from(async_users_table).count_distinct_async(async_users_table["score"]);
        EXPECT_EQ(distinct_scores, 3u);

        // exists_async
        bool has_alice = co_await db.from(async_users_table).where(async_users_table["name"] == "Alice").exists_async();
        EXPECT_TRUE(has_alice);

        bool has_dave = co_await db.from(async_users_table).where(async_users_table["name"] == "Dave").exists_async();
        EXPECT_FALSE(has_dave);
    }());
}

// 3. Update, Remove, and Upsert Async
TEST(AsyncOperationsTest, ModificationsAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        int64_t id = co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 90.0});

        // update_async via QueryBuilder
        size_t updated = co_await db.from(async_users_table)
                                    .where(async_users_table["id"] == id)
                                    .update_async({async_users_table["age"] = 31});
        EXPECT_EQ(updated, 1u);

        auto check = co_await db.from(async_users_table)
                                .where(async_users_table["id"] == id)
                                .first_async();
        EXPECT_TRUE(check.has_value());
        EXPECT_EQ(check->age, 31);

        // upsert_async
        size_t upserted = co_await db.upsert_async(
            async_users_table,
            AsyncUser{id, "Alice Updated", 32, 99.0},
            {"id"},
            {"name", "age", "score"}
        );
        EXPECT_GT(upserted, 0u);

        check = co_await db.from(async_users_table).where(async_users_table["id"] == id).first_async();
        EXPECT_TRUE(check.has_value());
        EXPECT_EQ(check->name, "Alice Updated");
        EXPECT_EQ(check->age, 32);

        // remove_async
        size_t removed = co_await db.from(async_users_table)
                                    .where(async_users_table["id"] == id)
                                    .remove_async();
        EXPECT_EQ(removed, 1u);

        size_t remaining = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(remaining, 0u);
    }());
}

// 4. Batch CRUD Async (insert_many, update_many, delete_many, upsert_many, truncate)
TEST(AsyncOperationsTest, BatchOperationsAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        std::vector<AsyncUser> users = {
            {1, "User1", 21, 70.0},
            {2, "User2", 22, 75.0},
            {3, "User3", 23, 80.0},
            {4, "User4", 24, 85.0}
        };

        co_await db.insert_many_async(async_users_table, users, 2);
        size_t count = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(count, 4u);

        // update_many_async
        std::vector<AsyncUser> updated_users = {
            {1, "User1_Mod", 31, 71.0},
            {2, "User2_Mod", 32, 76.0}
        };
        size_t affected = co_await db.update_many_async(async_users_table, updated_users, 2);
        EXPECT_EQ(affected, 2u);

        auto u1 = co_await db.from(async_users_table).where(async_users_table["id"] == 1).first_async();
        EXPECT_TRUE(u1.has_value());
        EXPECT_EQ(u1->name, "User1_Mod");

        // upsert_many_async
        std::vector<AsyncUser> upsert_users = {
            {2, "User2_Upserted", 40, 99.0},
            {5, "User5_New", 25, 90.0}
        };
        co_await db.upsert_many_async(async_users_table, upsert_users, {"id"});
        count = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(count, 5u);

        // delete_many_async
        std::vector<int64_t> to_delete = {1, 2, 5};
        size_t deleted = co_await db.delete_many_async(async_users_table, to_delete, 2);
        EXPECT_EQ(deleted, 3u);

        count = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(count, 2u);

        // truncate_async
        co_await db.truncate_async(async_users_table);
        count = co_await db.from(async_users_table).count_async();
        EXPECT_EQ(count, 0u);
    }());
}

// 5. Multi-Table Joins Async
TEST(AsyncOperationsTest, JoinsAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);
        co_await db.ensure_table_async(async_orders_table);
        co_await db.ensure_table_async(async_details_table);

        int64_t u1 = co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 90.0});
        int64_t u2 = co_await db.insert_async(async_users_table, AsyncUser{0, "Bob", 25, 80.0});

        int64_t o1 = co_await db.insert_async(async_orders_table, AsyncOrder{0, u1, "Laptop", 1200.0});
        int64_t o2 = co_await db.insert_async(async_orders_table, AsyncOrder{0, u1, "Mouse", 25.0});

        co_await db.insert_async(async_details_table, AsyncDetail{0, o1, "Express delivery"});

        // 2-table INNER JOIN async
        auto user_orders = co_await db.from(async_users_table)
                                      .join(async_orders_table)
                                      .on(async_users_table["id"] == async_orders_table["user_id"])
                                      .order_by(async_orders_table["id"])
                                      .to_list_async();

        EXPECT_EQ(user_orders.size(), 2u);
        EXPECT_EQ(user_orders[0].first.name, "Alice");
        EXPECT_EQ(user_orders[0].second.product, "Laptop");
        EXPECT_EQ(user_orders[1].second.product, "Mouse");

        // 2-table LEFT JOIN async (Bob has no orders)
        auto all_users_orders = co_await db.from(async_users_table)
                                           .left_join(async_orders_table)
                                           .on(async_users_table["id"] == async_orders_table["user_id"])
                                           .order_by(async_users_table["id"])
                                           .to_list_async();

        EXPECT_EQ(all_users_orders.size(), 3u);
        EXPECT_EQ(all_users_orders[2].first.name, "Bob");
        EXPECT_FALSE(all_users_orders[2].second.has_value());

        // 3-table JOIN async
        auto full_details = co_await db.from(async_users_table)
                                       .join(async_orders_table)
                                       .on(async_users_table["id"] == async_orders_table["user_id"])
                                       .join(async_details_table)
                                       .on(async_orders_table["id"] == async_details_table["order_id"])
                                       .to_list_async();

        EXPECT_EQ(full_details.size(), 1u);
        EXPECT_EQ(std::get<0>(full_details[0]).name, "Alice");
        EXPECT_EQ(std::get<1>(full_details[0]).product, "Laptop");
        EXPECT_EQ(std::get<2>(full_details[0]).note, "Express delivery");
    }());
}

// 6. Set Operations Async (UNION / INTERSECT / EXCEPT)
TEST(AsyncOperationsTest, SetOperationsAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 90.0});
        co_await db.insert_async(async_users_table, AsyncUser{0, "Bob", 20, 80.0});
        co_await db.insert_async(async_users_table, AsyncUser{0, "Charlie", 40, 70.0});

        auto q1 = db.from(async_users_table).where(async_users_table["age"] <= 30);
        auto q2 = db.from(async_users_table).where(async_users_table["age"] >= 30);

        // union_with async
        auto union_res = co_await q1.union_with(q2).order_by(async_users_table["name"]).to_list_async();
        EXPECT_EQ(union_res.size(), 3u);

        // intersect async
        auto intersect_res = co_await q1.intersect(q2).to_list_async();
        EXPECT_EQ(intersect_res.size(), 1u);
        EXPECT_EQ(intersect_res[0].name, "Alice");

        // count_async on SetOpQueryBuilder
        size_t count = co_await q1.union_with(q2).count_async();
        EXPECT_EQ(count, 3u);
    }());
}

// 7. Prepared Queries Async
TEST(AsyncOperationsTest, PreparedQueryAsync) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        co_await db.insert_async(async_users_table, AsyncUser{0, "Alice", 30, 90.0});
        co_await db.insert_async(async_users_table, AsyncUser{0, "Bob", 20, 80.0});

        auto prep = db.from(async_users_table)
                      .where(async_users_table["age"] >= param<int>(0))
                      .prepare<int>();

        auto res25 = co_await prep.execute_async(25);
        EXPECT_EQ(res25.size(), 1u);
        EXPECT_EQ(res25[0].name, "Alice");

        auto first_item = co_await prep.first_async(15);
        EXPECT_TRUE(first_item.has_value());

        // PreparedCommand async
        auto cmd = db.from(async_users_table)
                     .where(async_users_table["name"] == param<std::string>(0))
                     .prepare_update(std::vector<expr::AssignExpr>{
                         async_users_table["age"] = param<int>(1)
                     });

        size_t affected = co_await cmd.execute_async(std::string("Bob"), 99);
        EXPECT_EQ(affected, 1u);

        auto bob = co_await db.from(async_users_table).where(async_users_table["name"] == "Bob").first_async();
        EXPECT_TRUE(bob.has_value());
        EXPECT_EQ(bob->age, 99);
    }());
}

// 8. Connection Pool Asynchronous Acquisition & Saturation
TEST(AsyncOperationsTest, ConnectionPoolAsyncAcquire) {
    PoolConfig config;
    config.min_connections = 1;
    config.max_connections = 2; // only 2 connections allowed

    auto pool = make_pool<sqlite>(":memory:", config);

    auto first = pool->acquire_async().to_future();
    auto second = pool->acquire_async().to_future();
    auto a = first.get();
    auto b = second.get();
    ASSERT_EQ(pool->active_count(), 2u);

    auto waiting = pool->with_context_async([name = std::string("Deferred")](auto& ctx) {
        ctx.ensure_table(async_users_table);
        return ctx.insert(async_users_table, AsyncUser{0, name, 25, 1.0});
    }).to_future();
    EXPECT_EQ(waiting.wait_for(std::chrono::milliseconds(25)), std::future_status::timeout);
    a = {};
    EXPECT_GT(waiting.get(), 0);
    b = {};
    EXPECT_EQ(pool->active_count(), 0u);
}

TEST(AsyncOperationsTest, CoroutineAndFutureShareLeaseAndShutdown) {
    auto pool = make_pool<sqlite>(":memory:", PoolConfig{1, 1});
    auto lease = pool->acquire_async().get();
    lease.get_context().ensure_table(async_users_table);
    auto insert = pool->submit([](auto& db) {
        return db.insert(async_users_table, AsyncUser{0, "Shared", 24, 1.0});
    });
    EXPECT_EQ(insert.wait_for(std::chrono::milliseconds(25)), std::future_status::timeout);
    lease = {};
    EXPECT_GT(insert.get(), 0);
    EXPECT_EQ(pool->with_context_async([](auto& db) {
        return db.from(async_users_table).count();
    }).get(), 1u);

    auto pending = pool->acquire_async();
    pool->close();
    EXPECT_THROW(pending.get(), DbException);
    EXPECT_THROW(pool->submit([](auto&) {}).get(), DbException);
}

TEST(AsyncOperationsTest, PoolTimeoutCancellationAndClose) {
    using namespace std::chrono_literals;
    auto pool = make_pool<sqlite>(":memory:", PoolConfig{1, 1, 50ms});
    auto held = pool->acquire();
    EXPECT_THROW(pool->acquire_async().get(), DbException);

    std::stop_source source;
    auto options = ExecutionOptions{10, source.get_token()};
    auto waiting = pool->acquire_async(options).to_future();
    EXPECT_EQ(waiting.wait_for(20ms), std::future_status::timeout);
    source.request_stop();
    EXPECT_EQ(waiting.wait_for(1s), std::future_status::ready);
    EXPECT_THROW(waiting.get(), OperationCancelled);

    auto closing = pool->acquire_async(ExecutionOptions{10, {}}).to_future();
    pool->close();
    EXPECT_THROW(closing.get(), DbException);
}

TEST(AsyncOperationsTest, DeferredArgumentsAndStreamOpening) {
    auto db = connect<sqlite>(":memory:");
    auto stream = db.from(async_users_table).stream_async();
    auto raw = db.connection().stream_async(std::string("SELECT name FROM async_users"));
    db.ensure_table(async_users_table);
    auto insert = db.insert_async(async_users_table, AsyncUser{0, "Deferred", 20, 1.0});
    EXPECT_GT(insert.get(), 0);
    auto batch = db.insert_many_async(async_users_table,
        std::vector<AsyncUser>{{0, "Second", 22, 2.0}});
    batch.get();
    auto sql = db.execute_raw_async(std::string("UPDATE async_users SET age = 42"));
    sql.get();
    ASSERT_TRUE(stream.next().get());
    EXPECT_EQ(stream.current().age, 42);
    ASSERT_TRUE(raw.next().get());
    EXPECT_TRUE(raw.next().get());
    EXPECT_FALSE(raw.next().get());
}

TEST(AsyncOperationsTest, QueryForwardsTimeoutToStatement) {
    struct BusyTimeout { int timeout; };
    const auto settings = table<BusyTimeout>("pragma_busy_timeout",
        column("timeout", &BusyTimeout::timeout));
    auto db = connect<sqlite>(":memory:");
    ExecutionOptions options;
    options.query_timeout_seconds = 3;
    auto row = db.from(settings).first_async(options).get();
    ASSERT_TRUE(row);
    EXPECT_EQ(row->timeout, 3000);
}

TEST(AsyncOperationsTest, CancelBufferedStream) {
    auto db = connect<sqlite>(":memory:");
    std::stop_source source;
    ExecutionOptions options;
    options.stop_token = source.get_token();
    auto stream = db.connection().stream_async("SELECT 1 UNION ALL SELECT 2", {}, options);
    ASSERT_TRUE(stream.next().get());
    source.request_stop();
    EXPECT_THROW(stream.next().get(), OperationCancelled);
}

TEST(AsyncOperationsTest, BoundedExecutor) {
    auto exec = std::make_shared<DefaultThreadPool>(1, 1);
    std::promise<void> started, release;
    auto gate = release.get_future();
    exec->post([&] { started.set_value(); gate.wait(); });
    started.get_future().wait();
    auto task = schedule(exec, [value = std::string("owned")] { return value; });
    auto queued = task.to_future();
    EXPECT_THROW(schedule(exec, [] {}).get(), DbException);
    release.set_value();
    EXPECT_EQ(queued.get(), "owned");
}

// 9. Asynchronous Chunked Streaming
TEST(AsyncOperationsTest, AsyncEntityStreaming) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        // Insert 150 rows (exceeds single chunk size 64)
        std::vector<AsyncUser> bulk;
        bulk.reserve(150);
        for (int i = 1; i <= 150; ++i) {
            bulk.push_back(AsyncUser{i, "User" + std::to_string(i), 20 + (i % 30), 50.0 + (i % 50)});
        }
        co_await db.insert_many_async(async_users_table, bulk, 50);

        // Stream async
        auto stream = db.from(async_users_table)
                        .order_by(async_users_table["id"])
                        .stream_async();

        int count = 0;
        int last_id = 0;
        while (co_await stream.next()) {
            count++;
            const auto& user = stream.current();
            EXPECT_EQ(user.id, last_id + 1);
            last_id = static_cast<int>(user.id);
        }

        EXPECT_EQ(count, 150);

        // Raw SQL stream_async
        auto raw_stream = db.connection().stream_async("SELECT id, name FROM async_users ORDER BY id LIMIT 5");
        int raw_count = 0;
        while (co_await raw_stream.next()) {
            raw_count++;
            EXPECT_GT(raw_stream.current().get_int64(0), 0);
            EXPECT_FALSE(raw_stream.current().get_string(1).empty());
        }
        EXPECT_EQ(raw_count, 5);
    }());
}

// 10. Cooperative Cancellation via stop_token
TEST(AsyncOperationsTest, CooperativeCancellation) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);

        std::stop_source stop_source;
        stop_source.request_stop(); // Request stop immediately

        ExecutionOptions options;
        options.stop_token = stop_source.get_token();

        EXPECT_THROW({
            co_await db.from(async_users_table).to_list_async(options);
        }, OperationCancelled);
    }());
}

// 11. Exception Propagation across coroutine boundary
TEST(AsyncOperationsTest, ExceptionPropagation) {
    auto db = cpplinq::connect<sqlite>(":memory:");

    run_blocking([&]() -> Task<void> {
        bool caught = false;
        try {
            co_await db.execute_raw_async("SYNTAX ERROR IN SQL STATEMENT!!!");
        } catch (const DbException&) {
            caught = true;
        }
        EXPECT_TRUE(caught);
    }());
}

// 12. Non-coroutine bridges: .get() and .to_future()
TEST(AsyncOperationsTest, NonCoroutineBridges) {
    auto db = cpplinq::connect<sqlite>(":memory:");
    db.ensure_table(async_users_table);
    db.insert(async_users_table, AsyncUser{0, "SyncBridgeUser", 28, 91.0});

    // Test task.get() directly from synchronous test thread
    auto task1 = db.from(async_users_table).count_async();
    size_t count = task1.get();
    EXPECT_EQ(count, 1u);

    auto average_task = db.from(async_users_table).avg_async(async_users_table["score"]);
    EXPECT_EQ(average_task.get(), std::optional<double>{91.0});

    // Test task.to_future()
    auto task2 = db.from(async_users_table).to_list_async();
    std::future<ChunkedList<AsyncUser, 64>> fut = task2.to_future();
    auto list = fut.get();
    EXPECT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].name, "SyncBridgeUser");
}

// 13. Custom Executor Integration
TEST(AsyncOperationsTest, CustomExecutor) {
    class CustomCountingExecutor : public IAsyncExecutor {
    public:
        void post(std::function<void()> work) override {
            dispatched_count_++;
            std::thread([w = std::move(work)]() {
                w();
            }).detach();
        }
        size_t dispatched_count() const { return dispatched_count_.load(); }
    private:
        std::atomic<size_t> dispatched_count_{0};
    };

    auto custom_exec = std::make_shared<CustomCountingExecutor>();
    auto db = cpplinq::connect<sqlite>(":memory:", custom_exec);

    run_blocking([&]() -> Task<void> {
        co_await db.ensure_table_async(async_users_table);
        co_await db.insert_async(async_users_table, AsyncUser{0, "ExecutorUser", 33, 85.0});
        auto list = co_await db.from(async_users_table).to_list_async({}, custom_exec);
        EXPECT_EQ(list.size(), 1u);
        EXPECT_GT(custom_exec->dispatched_count(), 0u);
    }());
}
