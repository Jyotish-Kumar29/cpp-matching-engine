#include <benchmark/benchmark.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

// System-dependent benchmarks for studying concurrency, workload
// behavior, and scaling.
//
// Results depend on hardware, CPU frequency, cache state, OS
// scheduling, contention, and background system activity. These
// benchmarks are best used for relative comparisons on the same
// environment rather than fixed cross-machine performance baselines.

// -----------------------------------------------------------------------------
// Concurrent workload
// -----------------------------------------------------------------------------

// Measures concurrent order submission through a shared OrderProcessor.
//
// Thread creation and test-data setup are excluded from the measured
// interval. The timed region covers only the concurrent workload.
static void BM_ThreadedSubmission(benchmark::State& state) {
    const int num_threads = state.range(0);

    for (auto _ : state) {
        MatchingEngine engine;
        OrderBook order_book;
        TradeBook trade_book;
        UserBook user_book;
        OrderProcessor processor(engine, order_book, trade_book, user_book);

        std::vector<uint64_t> user_ids;
        user_ids.reserve(num_threads);

        for (int i = 0; i < num_threads; ++i) {
            user_ids.push_back(user_book.register_user(
                "user_" + std::to_string(i) + "_" + std::to_string(state.iterations()), "pass"));
        }

        std::atomic<uint64_t> order_counter{0};
        std::atomic<bool> start{false};

        std::vector<std::thread> threads;
        threads.reserve(num_threads);

        // Workers are created before timing begins and wait for the
        // start flag so that the measured phase starts approximately
        // concurrently across all workers.
        for (int t = 0; t < num_threads; ++t) {
            threads.emplace_back([&, t]() {
                while (!start.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }

                for (int i = 0; i < 100; ++i) {
                    const uint64_t client_order_id =
                        order_counter.fetch_add(1, std::memory_order_relaxed);

                    const Side side = (client_order_id % 2 == 0) ? Side::BUY : Side::SELL;

                    processor.handle_new_order(user_ids[t], side, 100, 1, client_order_id);
                }
            });
        }

        const auto start_time = std::chrono::steady_clock::now();

        start.store(true, std::memory_order_release);

        for (auto& thread : threads) {
            thread.join();
        }

        const auto end_time = std::chrono::steady_clock::now();

        const double elapsed_seconds = std::chrono::duration<double>(end_time - start_time).count();

        state.SetIterationTime(elapsed_seconds);
    }

    state.SetItemsProcessed(static_cast<int64_t>(state.range(0)) * 100);
}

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

// Varies worker count to observe concurrency scaling and contention
// in the shared order-processing path.
BENCHMARK(BM_ThreadedSubmission)
    ->RangeMultiplier(2)
    ->Range(1, 8)
    ->UseManualTime()
    ->Unit(benchmark::kMillisecond)
    ->Repetitions(3);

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
