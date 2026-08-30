#include <benchmark/benchmark.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <vector>

// Throughput benchmarks for common order-book workloads.
//
// Results depend on hardware, CPU frequency, cache state, OS scheduling,
// and system load. These benchmarks are intended primarily for performance
// tracking and regression detection on a consistent environment.

class ThroughputFixture : public benchmark::Fixture {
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
// Order throughput
// -----------------------------------------------------------------------------

// Measures throughput of non-crossing BUY orders.
// Each order remains on the book, so the resting order count grows
// throughout the benchmark.
BENCHMARK_DEFINE_F(ThroughputFixture, BM_OrderThroughput)
(benchmark::State& state) {
    uint64_t client_order_id = 0;

    for (auto _ : state) {
        ProcessResult result =
            processor.handle_new_order(user_id, Side::BUY, 90, 1, client_order_id++);

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());

    state.counters["orders_per_second"] =
        benchmark::Counter(state.iterations(), benchmark::Counter::kIsRate);
}

// -----------------------------------------------------------------------------
// Trade throughput
// -----------------------------------------------------------------------------

// Measures throughput of a matching workload.
//
// BUY and SELL orders alternate at the same price. Each SELL normally
// matches the preceding BUY, producing one trade per completed pair.
BENCHMARK_DEFINE_F(ThroughputFixture, BM_TradeThroughput)
(benchmark::State& state) {
    uint64_t client_order_id = 0;
    uint64_t total_trades = 0;

    for (auto _ : state) {
        const bool is_buy = (client_order_id % 2 == 0);
        const Side side = is_buy ? Side::BUY : Side::SELL;
        const uint64_t trader = is_buy ? user_id : counterparty_id;

        ProcessResult result = processor.handle_new_order(trader, side, 100, 1, client_order_id++);

        total_trades += result.trade_ids.size();

        benchmark::DoNotOptimize(result);
    }

    state.SetItemsProcessed(state.iterations());
    state.counters["trades"] = benchmark::Counter(total_trades);
    state.counters["trades_per_second"] =
        benchmark::Counter(total_trades, benchmark::Counter::kIsRate);
}

// -----------------------------------------------------------------------------
// Mixed workload
// -----------------------------------------------------------------------------

// Measures a mixed order-book workload consisting of approximately:
//   80% new non-crossing orders
//   20% cancellations of previously resting orders
//
// Orders are deliberately placed at non-crossing prices so that the
// cancellation target remains on the book. Matching throughput is
// measured separately by BM_TradeThroughput.
BENCHMARK_DEFINE_F(ThroughputFixture, BM_MixedWorkload)
(benchmark::State& state) {
    uint64_t client_order_id = 0;
    uint64_t last_resting_order_id = 0;
    uint64_t cancel_count = 0;

    for (auto _ : state) {
        if (client_order_id % 5 == 4) {
            if (last_resting_order_id != 0) {
                ProcessResult result = processor.handle_cancel(user_id, last_resting_order_id);

                if (result.outcome == RequestOutcome::SUCCESS) {
                    ++cancel_count;
                    last_resting_order_id = 0;
                }

                benchmark::DoNotOptimize(result);
            }
        } else {
            const Side side = (client_order_id % 2 == 0) ? Side::BUY : Side::SELL;

            const uint64_t price = (side == Side::BUY) ? 90 : 110;

            ProcessResult result =
                processor.handle_new_order(user_id, side, price, 1, client_order_id);

            if (result.outcome == RequestOutcome::SUCCESS) {
                last_resting_order_id = result.order_id;
            }

            benchmark::DoNotOptimize(result);
        }

        ++client_order_id;
    }

    state.SetItemsProcessed(state.iterations());

    state.counters["successful_cancels"] = benchmark::Counter(cancel_count);

    state.counters["cancel_rate"] = benchmark::Counter(cancel_count, benchmark::Counter::kIsRate);
}

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

BENCHMARK_REGISTER_F(ThroughputFixture, BM_OrderThroughput)
    ->Iterations(100000)
    ->UseRealTime()
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(ThroughputFixture, BM_TradeThroughput)
    ->Iterations(100000)
    ->UseRealTime()
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_REGISTER_F(ThroughputFixture, BM_MixedWorkload)
    ->Iterations(100000)
    ->UseRealTime()
    ->Unit(benchmark::kMicrosecond)
    ->Repetitions(3)
    ->ReportAggregatesOnly();

BENCHMARK_MAIN();
