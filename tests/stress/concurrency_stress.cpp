//
// Not a gtest target by design. This binary is built and run in three
// configurations:
//   - normal build
//   - ThreadSanitizer (authoritative race-detection run)
//   - ASan + UBSan (memory and undefined-behavior checks)
//
// The test continuously exercises the shared OrderProcessor and checks
// invariants while concurrent writers and readers are active:
//   - every returned order_id can be retrieved
//   - every returned trade_id can be retrieved
//   - every trade references retrievable buy/sell orders
//   - qty_remaining never exceeds qty_original
//   - cancelling an owned order returns an expected outcome and does not hang
//

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

static std::atomic<uint64_t> g_failures{0};
static std::atomic<uint64_t> g_max_order_id{0};
static std::atomic<uint64_t> g_max_trade_id{0};

#define CHECK(cond, msg)                                                                      \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            g_failures.fetch_add(1, std::memory_order_relaxed);                               \
            std::cerr << "INVARIANT FAILED: " << msg << " at " << __FILE__ << ":" << __LINE__ \
                      << "\n";                                                                \
        }                                                                                     \
    } while (0)

static void trader_thread(OrderProcessor& processor, uint64_t user_id, int seed,
                          std::atomic<bool>& stop) {
    std::mt19937 rng(seed);

    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<uint64_t> price_dist(95, 105);
    std::uniform_int_distribution<uint64_t> qty_dist(1, 5);
    std::uniform_int_distribution<int> action_dist(0, 9);

    std::vector<uint64_t> my_order_ids;
    uint64_t client_order_id = 0;

    while (!stop.load(std::memory_order_relaxed)) {
        // Approximately 10% of operations are cancellation attempts.
        if (action_dist(rng) == 9 && !my_order_ids.empty()) {
            const uint64_t order_id = my_order_ids[rng() % my_order_ids.size()];

            ProcessResult result = processor.handle_cancel(user_id, order_id);

            CHECK(result.outcome == RequestOutcome::SUCCESS ||
                      result.outcome == RequestOutcome::ALREADY_TERMINAL ||
                      result.outcome == RequestOutcome::NOT_FOUND,
                  "handle_cancel returned an unexpected outcome");

            continue;
        }

        const Side side = side_dist(rng) == 0 ? Side::BUY : Side::SELL;

        const uint64_t price = price_dist(rng);
        const uint64_t qty = qty_dist(rng);

        ProcessResult result =
            processor.handle_new_order(user_id, side, price, qty, client_order_id++);

        CHECK(result.outcome == RequestOutcome::SUCCESS, "handle_new_order did not succeed");

        my_order_ids.push_back(result.order_id);

        uint64_t previous_max = g_max_order_id.load(std::memory_order_relaxed);

        while (result.order_id > previous_max &&
               !g_max_order_id.compare_exchange_weak(previous_max, result.order_id,
                                                     std::memory_order_relaxed)) {
        }

        Order order_snapshot;

        CHECK(processor.get_order(result.order_id, order_snapshot),
              "order_id returned by handle_new_order "
              "was not found via get_order");

        CHECK(order_snapshot.qty_remaining <= order_snapshot.qty_original,
              "qty_remaining exceeded qty_original");

        for (uint64_t trade_id : result.trade_ids) {
            uint64_t previous_max_trade = g_max_trade_id.load(std::memory_order_relaxed);

            while (trade_id > previous_max_trade &&
                   !g_max_trade_id.compare_exchange_weak(previous_max_trade, trade_id,
                                                         std::memory_order_relaxed)) {
            }

            Trade trade;

            CHECK(processor.get_trade(trade_id, trade),
                  "trade_id returned by handle_new_order "
                  "was not found via get_trade");

            CHECK(trade.quantity > 0, "trade quantity was zero");

            Order buy_snapshot;
            Order sell_snapshot;

            CHECK(processor.get_order(trade.buy_order_id, buy_snapshot),
                  "trade's buy_order_id was not found "
                  "via get_order");

            CHECK(processor.get_order(trade.sell_order_id, sell_snapshot),
                  "trade's sell_order_id was not found "
                  "via get_order");
        }
    }
}

static void reader_thread(OrderProcessor& processor, std::atomic<bool>& stop) {
    std::mt19937 rng(std::random_device{}());

    while (!stop.load(std::memory_order_relaxed)) {
        const uint64_t max_order_id = g_max_order_id.load(std::memory_order_relaxed);

        if (max_order_id > 0) {
            const uint64_t order_id = 1 + (rng() % max_order_id);

            Order snapshot;

            if (processor.get_order(order_id, snapshot)) {
                CHECK(snapshot.qty_remaining <= snapshot.qty_original,
                      "reader saw qty_remaining > qty_original");
            }
        }

        const uint64_t max_trade_id = g_max_trade_id.load(std::memory_order_relaxed);

        if (max_trade_id > 0) {
            const uint64_t trade_id = 1 + (rng() % max_trade_id);

            Trade trade;

            if (processor.get_trade(trade_id, trade)) {
                CHECK(trade.quantity > 0, "reader saw a zero-quantity trade");
            }
        }
    }
}

int main(int argc, char** argv) {
    int num_traders = 6;
    int num_readers = 4;
    int duration_seconds = 5;

    if (argc >= 2) {
        num_traders = std::atoi(argv[1]);
    }

    if (argc >= 3) {
        num_readers = std::atoi(argv[2]);
    }

    if (argc >= 4) {
        duration_seconds = std::atoi(argv[3]);
    }

    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;

    OrderProcessor processor(engine, order_book, trade_book, user_book);

    std::vector<uint64_t> user_ids;
    user_ids.reserve(static_cast<size_t>(num_traders));

    for (int i = 0; i < num_traders; ++i) {
        user_ids.push_back(user_book.register_user("stress_user_" + std::to_string(i), "pw"));
    }

    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;

    threads.reserve(static_cast<size_t>(num_traders + num_readers));

    std::cout << "Starting concurrency stress test:\n"
              << "  Traders: " << num_traders << "\n"
              << "  Readers: " << num_readers << "\n"
              << "  Duration: " << duration_seconds << "s\n\n";

    for (int i = 0; i < num_traders; ++i) {
        threads.emplace_back(trader_thread, std::ref(processor), user_ids[i], i, std::ref(stop));
    }

    for (int i = 0; i < num_readers; ++i) {
        threads.emplace_back(reader_thread, std::ref(processor), std::ref(stop));
    }

    std::this_thread::sleep_for(std::chrono::seconds(duration_seconds));

    stop.store(true, std::memory_order_relaxed);

    for (auto& thread : threads) {
        thread.join();
    }

    const uint64_t failures = g_failures.load(std::memory_order_relaxed);

    std::cout << "\n=== concurrency_stress summary ===\n"
              << "traders=" << num_traders << " readers=" << num_readers
              << " duration=" << duration_seconds << "s\n"
              << "max order_id seen=" << g_max_order_id.load()
              << " max trade_id seen=" << g_max_trade_id.load() << "\n"
              << "invariant failures=" << failures << "\n";

    if (failures == 0) {
        std::cout << "RESULT: PASS\n";
    } else {
        std::cout << "RESULT: FAIL\n";
    }

    return failures == 0 ? 0 : 1;
}