#include <gtest/gtest.h>

#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

class OrderProcessorTest : public ::testing::Test {
protected:
    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor;

    uint64_t user1 = 0;
    uint64_t user2 = 0;

    OrderProcessorTest() : processor(engine, order_book, trade_book, user_book) {}

    void SetUp() override {
        user1 = user_book.register_user("user1", "pass1");

        user2 = user_book.register_user("user2", "pass2");
    }
};

TEST_F(OrderProcessorTest, RejectsOrderForUnknownUser) {
    constexpr uint64_t unknown_user = 999999;

    ProcessResult result = processor.handle_new_order(unknown_user, Side::BUY, 100, 10, 1);

    EXPECT_EQ(result.outcome, RequestOutcome::INVALID_INPUT);

    EXPECT_EQ(result.status, OrderStatus::REJECTED);
}

TEST_F(OrderProcessorTest, RejectsInvalidQuantity) {
    ProcessResult result = processor.handle_new_order(user1, Side::BUY, 100, 0, 1);

    EXPECT_EQ(result.outcome, RequestOutcome::INVALID_INPUT);

    EXPECT_EQ(result.status, OrderStatus::REJECTED);
}

TEST_F(OrderProcessorTest, RejectsInvalidPrice) {
    ProcessResult result = processor.handle_new_order(user1, Side::BUY, 0, 10, 1);

    EXPECT_EQ(result.outcome, RequestOutcome::INVALID_INPUT);

    EXPECT_EQ(result.status, OrderStatus::REJECTED);
}

TEST_F(OrderProcessorTest, NewOrderGetsOrderId) {
    ProcessResult result = processor.handle_new_order(user1, Side::BUY, 100, 10, 1);

    ASSERT_EQ(result.outcome, RequestOutcome::SUCCESS);

    EXPECT_GT(result.order_id, 0);

    Order order;

    EXPECT_TRUE(processor.get_order(result.order_id, order));

    EXPECT_EQ(order.order_id, result.order_id);
}

TEST_F(OrderProcessorTest, GetOrderReturnsFalseForNonexistent) {
    Order order;

    EXPECT_FALSE(processor.get_order(99999, order));
}

TEST_F(OrderProcessorTest, GetTradeReturnsFalseForNonexistent) {
    Trade trade;

    EXPECT_FALSE(processor.get_trade(99999, trade));
}

TEST_F(OrderProcessorTest, PartialFillUpdatesBothOrders) {
    ProcessResult sell = processor.handle_new_order(user1, Side::SELL, 100, 50, 1);

    ProcessResult buy = processor.handle_new_order(user2, Side::BUY, 100, 30, 1);

    ASSERT_EQ(buy.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(buy.status, OrderStatus::FILLED);

    EXPECT_EQ(buy.qty_filled, 30);

    Order sell_order;

    ASSERT_TRUE(processor.get_order(sell.order_id, sell_order));

    EXPECT_EQ(sell_order.qty_remaining, 20);

    EXPECT_EQ(sell_order.status, OrderStatus::PARTIAL);
}

TEST_F(OrderProcessorTest, MultipleMatchesCreateMultipleTrades) {
    const uint64_t user3 = user_book.register_user("user3", "pass3");

    processor.handle_new_order(user1, Side::SELL, 100, 10, 1);
    processor.handle_new_order(user2, Side::SELL, 100, 10, 2);

    ProcessResult buy = processor.handle_new_order(user3, Side::BUY, 100, 20, 1);

    ASSERT_EQ(buy.outcome, RequestOutcome::SUCCESS);
    EXPECT_EQ(buy.status, OrderStatus::FILLED);
    ASSERT_EQ(buy.trade_ids.size(), 2);
}

TEST_F(OrderProcessorTest, CancelThenPlaceNewOrder) {
    ProcessResult order = processor.handle_new_order(user1, Side::BUY, 100, 10, 1);

    ProcessResult cancel = processor.handle_cancel(user1, order.order_id);

    ASSERT_EQ(cancel.outcome, RequestOutcome::SUCCESS);

    ProcessResult new_order = processor.handle_new_order(user1, Side::BUY, 100, 10, 2);

    EXPECT_EQ(new_order.outcome, RequestOutcome::SUCCESS);
}

TEST_F(OrderProcessorTest, DoubleCancelFails) {
    ProcessResult order = processor.handle_new_order(user1, Side::BUY, 100, 10, 1);

    ProcessResult cancel1 = processor.handle_cancel(user1, order.order_id);

    ASSERT_EQ(cancel1.outcome, RequestOutcome::SUCCESS);

    ProcessResult cancel2 = processor.handle_cancel(user1, order.order_id);

    EXPECT_EQ(cancel2.outcome, RequestOutcome::ALREADY_TERMINAL);
}

TEST_F(OrderProcessorTest, UserOrdersTrackedCorrectly) {
    processor.handle_new_order(user1, Side::BUY, 100, 10, 1);

    processor.handle_new_order(user1, Side::SELL, 105, 20, 2);

    const std::vector<uint64_t> orders = user_book.get_order_ids(user1);

    const std::vector<uint64_t> user2_orders = user_book.get_order_ids(user2);

    EXPECT_EQ(orders.size(), 2);

    EXPECT_TRUE(user2_orders.empty());
}

TEST_F(OrderProcessorTest, UserTradesTrackedCorrectly) {
    processor.handle_new_order(user1, Side::SELL, 100, 10, 1);

    processor.handle_new_order(user2, Side::BUY, 100, 10, 1);

    const std::vector<uint64_t> user1_trades = user_book.get_trade_ids(user1);

    const std::vector<uint64_t> user2_trades = user_book.get_trade_ids(user2);

    ASSERT_EQ(user1_trades.size(), 1);

    ASSERT_EQ(user2_trades.size(), 1);

    EXPECT_EQ(user1_trades[0], user2_trades[0]);
}

TEST_F(OrderProcessorTest, ConcurrentOrderSubmission) {
    constexpr int kNumThreads = 10;
    constexpr int kOrdersPerThread = 100;

    std::vector<std::thread> threads;
    threads.reserve(kNumThreads);

    for (int thread_id = 0; thread_id < kNumThreads; ++thread_id) {
        threads.emplace_back([&, thread_id]() {
            const uint64_t user = (thread_id % 2 == 0) ? user1 : user2;

            const Side side = (thread_id % 2 == 0) ? Side::BUY : Side::SELL;

            for (int i = 0; i < kOrdersPerThread; ++i) {
                processor.handle_new_order(user, side, 100, 1,
                                           static_cast<uint64_t>(thread_id * kOrdersPerThread + i));
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    // Concurrent writers should not lose user-order records or corrupt
    // the shared OrderProcessor state.
    const std::vector<uint64_t> user1_orders = user_book.get_order_ids(user1);

    const std::vector<uint64_t> user2_orders = user_book.get_order_ids(user2);

    EXPECT_EQ(user1_orders.size() + user2_orders.size(), kNumThreads * kOrdersPerThread);
}

TEST_F(OrderProcessorTest, ConcurrentGetOperations) {
    std::vector<uint64_t> order_ids;
    order_ids.reserve(100);

    for (int i = 0; i < 100; ++i) {
        ProcessResult result = processor.handle_new_order(user1, Side::BUY, 100 + i, 10, i);

        ASSERT_EQ(result.outcome, RequestOutcome::SUCCESS);

        order_ids.push_back(result.order_id);
    }

    constexpr int kNumReaderThreads = 5;
    constexpr int kReadsPerThread = 1000;

    std::vector<std::thread> threads;
    threads.reserve(kNumReaderThreads);

    std::atomic<int> failures{0};

    for (int thread_id = 0; thread_id < kNumReaderThreads; ++thread_id) {
        threads.emplace_back([&]() {
            for (int i = 0; i < kReadsPerThread; ++i) {
                const uint64_t order_id = order_ids[static_cast<size_t>(i) % order_ids.size()];

                Order order;

                if (!processor.get_order(order_id, order)) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    EXPECT_EQ(failures.load(std::memory_order_relaxed), 0);
}