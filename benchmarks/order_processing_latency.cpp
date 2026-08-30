#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <vector>

// In-process order-processing latency benchmark.
//
// Measures OrderProcessor and matching-engine latency as the workload grows.
// Network, TCP, and epoll overhead are intentionally excluded.
//
// Each order count starts from a fresh engine state. Latency is measured
// independently for every order, then reported using average and percentile
// statistics.

using Clock = std::chrono::steady_clock;

int main() {
    const std::vector<int> order_counts = {100, 1000, 10000, 100000, 1000000, 10000000};

    constexpr int kLabelWidth = 15;

    std::cout << std::left << std::setw(kLabelWidth) << "Orders" << std::setw(kLabelWidth)
              << "Avg (us)" << std::setw(kLabelWidth) << "Median (us)" << std::setw(kLabelWidth)
              << "p90 (us)" << std::setw(kLabelWidth) << "p95 (us)" << std::setw(kLabelWidth)
              << "p99 (us)" << std::setw(kLabelWidth) << "p99.9 (us)" << std::setw(kLabelWidth)
              << "p99.99 (us)" << std::setw(kLabelWidth) << "Max (us)" << '\n';

    std::cout << std::string(kLabelWidth * 9, '-') << '\n';

    for (int num_orders : order_counts) {
        MatchingEngine engine;
        OrderBook order_book;
        TradeBook trade_book;
        UserBook user_book;
        OrderProcessor processor(engine, order_book, trade_book, user_book);

        const uint64_t seller_id = user_book.register_user("latency_seller", "pass");
        const uint64_t buyer_id = user_book.register_user("latency_buyer", "pass");

        std::vector<double> latencies;
        latencies.reserve(static_cast<size_t>(num_orders));

        for (int i = 0; i < num_orders; ++i) {
            const Side side = (i % 2 == 0) ? Side::SELL : Side::BUY;
            const uint64_t user_id = (side == Side::SELL) ? seller_id : buyer_id;

            const uint64_t price = 100 + static_cast<uint64_t>(i % 10);
            constexpr uint64_t qty = 1;
            const uint64_t client_order_id = static_cast<uint64_t>(i);

            const auto start = Clock::now();
            processor.handle_new_order(user_id, side, price, qty, client_order_id);
            const auto end = Clock::now();

            const double micros = std::chrono::duration<double, std::micro>(end - start).count();

            latencies.push_back(micros);
        }

        std::sort(latencies.begin(), latencies.end());

        const auto percentile = [&](double p) {
            const size_t index = static_cast<size_t>(p * static_cast<double>(latencies.size()));

            return latencies[std::min(index, latencies.size() - 1)];
        };

        double avg = 0.0;

        for (double latency : latencies) {
            avg += latency;
        }

        avg /= static_cast<double>(latencies.size());

        std::cout << std::left << std::setw(kLabelWidth) << num_orders << std::fixed
                  << std::setprecision(3) << std::setw(kLabelWidth) << avg << std::setw(kLabelWidth)
                  << percentile(0.50) << std::setw(kLabelWidth) << percentile(0.90)
                  << std::setw(kLabelWidth) << percentile(0.95) << std::setw(kLabelWidth)
                  << percentile(0.99) << std::setw(kLabelWidth) << percentile(0.999)
                  << std::setw(kLabelWidth) << percentile(0.9999) << std::setw(kLabelWidth)
                  << latencies.back() << '\n';

        std::cout.flush();
    }

    return 0;
}
