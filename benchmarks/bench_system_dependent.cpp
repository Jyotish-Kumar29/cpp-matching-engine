#include <benchmark/benchmark.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <chrono>
#include <vector>

// System-dependent benchmarks for studying concurrency, workload
// behavior, and scaling.
//
// Results depend on hardware, CPU frequency, cache state, OS
// scheduling, contention, and background system activity. These
// benchmarks are best used for relative comparisons on the same
// environment rather than fixed cross-machine performance baselines.

// -----------------------------------------------------------------------------
// Workload latency
// -----------------------------------------------------------------------------

// Measures handle_new_order() latency while the order book grows with
// resting SELL orders at the same price.
//
// This is a workload-level latency measurement rather than an isolated
// constant-size operation, so latency may change as the book grows.
static void BM_LatencyMeasurement(benchmark::State& state) {
    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor(engine, order_book, trade_book, user_book);

    const uint64_t user_id = user_book.register_user("latency_user", "pass");

    for (auto _ : state) {
        const auto start = std::chrono::steady_clock::now();

        processor.handle_new_order(user_id, Side::SELL, 100, 1, state.iterations());

        const auto end = std::chrono::steady_clock::now();

        const auto elapsed_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();

        state.SetIterationTime(static_cast<double>(elapsed_ns) / 1e9);
    }
}

// -----------------------------------------------------------------------------
// Batched workload
// -----------------------------------------------------------------------------

// Measures a batch of 100 order-processing operations together with
// construction and storage of their ProcessResult objects.
//
// This benchmark represents the complete batch workload; it should not
// be interpreted as a standalone heap-allocation benchmark.
static void BM_BatchedOrderProcessing(benchmark::State& state) {
    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor(engine, order_book, trade_book, user_book);

    const uint64_t user_id = user_book.register_user("batch_user", "pass");

    for (auto _ : state) {
        std::vector<ProcessResult> results;
        results.reserve(100);

        for (int i = 0; i < 100; ++i) {
            results.push_back(
                processor.handle_new_order(user_id, Side::SELL, 100 + (i % 10), 1, i));
        }

        benchmark::DoNotOptimize(results);
        benchmark::ClobberMemory();
    }

    state.SetItemsProcessed(state.iterations() * 100);
}

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

// Measures workload latency over a fixed number of operations.
// Timing is supplied explicitly through SetIterationTime().
BENCHMARK(BM_LatencyMeasurement)
    ->Iterations(1000)
    ->UseManualTime()
    ->Unit(benchmark::kNanosecond)
    ->Repetitions(3);

// Measures batches of 100 order-processing operations.
BENCHMARK(BM_BatchedOrderProcessing)->Iterations(10)->Unit(benchmark::kMillisecond)->Repetitions(3);

BENCHMARK_MAIN();
