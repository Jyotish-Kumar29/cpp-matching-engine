#include <benchmark/benchmark.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>

// Controlled microbenchmarks for individual engine operations.
//
// These benchmarks are intended for performance regression tracking
// on the same machine and build configuration. Results are affected
// by CPU frequency, cache state, OS scheduling, compiler optimizations,
// and other system-level factors.

class EngineOperationsFixture : public benchmark::Fixture {
public:
    void SetUp(const ::benchmark::State&) override {
        user_id = user_book.register_user("bench_user", "pass");
        counterparty_id = user_book.register_user("bench_counterparty", "pass");
    }

    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor{engine, order_book, trade_book, user_book};

    uint64_t user_id{};
    uint64_t counterparty_id{};
};

// -----------------------------------------------------------------------------
// OrderBook
// -----------------------------------------------------------------------------

// Measures raw OrderBook insertion cost.
// This bypasses OrderProcessor and MatchingEngine.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_OrderBookInsert)
(benchmark::State& state) {
    for (auto _ : state) {
        Order order(user_id, state.iterations(), Side::BUY, 100, 10, OrderStatus::NEW);

        uint64_t id = order_book.add(order);
        benchmark::DoNotOptimize(id);
    }

    state.SetItemsProcessed(state.iterations());
}

// Measures repeated OrderBook lookup.
// The initial 1,000 orders are created outside the timed loop.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_OrderBookLookup)
(benchmark::State& state) {
    std::vector<uint64_t> ids;
    ids.reserve(1000);

    for (uint64_t i = 0; i < 1000; ++i) {
        Order order(user_id, i, Side::BUY, 100, 10, OrderStatus::NEW);

        ids.push_back(order_book.add(order));
    }

    size_t idx = 0;

    for (auto _ : state) {
        Order& order = order_book.get(ids[idx % ids.size()]);
        benchmark::DoNotOptimize(order);
        ++idx;
    }

    state.SetItemsProcessed(state.iterations());
}

// -----------------------------------------------------------------------------
// Matching
// -----------------------------------------------------------------------------

// Measures the full order-processing path for a non-crossing BUY order.
// No asks are present, so every order becomes a resting order.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_MatchNoCross)
(benchmark::State& state) {
    for (auto _ : state) {
        ProcessResult result =
            processor.handle_new_order(user_id, Side::BUY, 90, 10, state.iterations());

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());
}

// Measures a single exact-price match.
//
// The resting SELL order is created outside the timed region so that
// the measured operation is the BUY-side crossing path only.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_MatchExactCross)
(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();

        ProcessResult sell = processor.handle_new_order(counterparty_id, Side::SELL, 100, 10,
                                                        state.iterations() * 2);

        state.ResumeTiming();

        ProcessResult buy =
            processor.handle_new_order(user_id, Side::BUY, 100, 10, state.iterations() * 2 + 1);

        benchmark::DoNotOptimize(sell);
        benchmark::DoNotOptimize(buy);
    }

    state.SetItemsProcessed(state.iterations());
}

// Measures cancellation of a resting order.
//
// Order creation is excluded from the timed region because this benchmark
// is intended to isolate the cancellation path.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_CancelRestingOrder)
(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();

        ProcessResult order =
            processor.handle_new_order(user_id, Side::BUY, 100, 10, state.iterations());

        state.ResumeTiming();

        ProcessResult result = processor.handle_cancel(user_id, order.order_id);

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());
}

// Measures multi-level price-time matching.
//
// Ten ask levels are prepared at prices 100-109, with five units
// resting at each level. The BUY order sweeps all 50 available units.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_PriceTimePriority)
(benchmark::State& state) {
    for (auto _ : state) {
        state.PauseTiming();

        for (uint64_t price = 100; price < 110; ++price) {
            processor.handle_new_order(counterparty_id, Side::SELL, price, 5, price);
        }

        state.ResumeTiming();

        ProcessResult result =
            processor.handle_new_order(user_id, Side::BUY, 110, 50, state.iterations());

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());
}

// -----------------------------------------------------------------------------
// UserBook
// -----------------------------------------------------------------------------

// Measures user authentication, including user lookup and
// password comparison.
BENCHMARK_DEFINE_F(EngineOperationsFixture, BM_UserAuthentication)
(benchmark::State& state) {
    const std::string password = "pass";

    for (auto _ : state) {
        bool result = user_book.authenticate_user(user_id, password);

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());
}

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

// Fixed iteration counts make benchmark runs more comparable and
// keep execution time reasonably predictable across repetitions.

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_OrderBookInsert)
    ->Iterations(10000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_OrderBookLookup)
    ->Iterations(100000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_MatchNoCross)
    ->Iterations(10000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_MatchExactCross)
    ->Iterations(10000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_CancelRestingOrder)
    ->Iterations(10000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_PriceTimePriority)
    ->Iterations(5000)
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(EngineOperationsFixture, BM_UserAuthentication)
    ->Iterations(100000)
    ->Unit(benchmark::kNanosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_MAIN();
