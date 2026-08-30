#include <gtest/gtest.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <string>
#include <vector>

class FullFlowTest : public ::testing::Test {
protected:
    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor;

    FullFlowTest() : processor(engine, order_book, trade_book, user_book) {}
};

TEST_F(FullFlowTest, CompleteLifecycle) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 100, 50, 1);

    EXPECT_EQ(sell_result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(sell_result.status, OrderStatus::NEW);

    ProcessResult buy_result = processor.handle_new_order(bob, Side::BUY, 100, 30, 1);

    EXPECT_EQ(buy_result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(buy_result.status, OrderStatus::FILLED);

    EXPECT_EQ(buy_result.qty_filled, 30);

    ASSERT_EQ(buy_result.trade_ids.size(), 1);

    const uint64_t trade_id = buy_result.trade_ids[0];

    Trade trade;

    EXPECT_TRUE(processor.get_trade(trade_id, trade));

    EXPECT_EQ(trade.buy_order_id, buy_result.order_id);

    EXPECT_EQ(trade.sell_order_id, sell_result.order_id);

    EXPECT_EQ(trade.price, 100);
    EXPECT_EQ(trade.quantity, 30);

    auto alice_trades = user_book.get_trade_ids(alice);

    auto bob_trades = user_book.get_trade_ids(bob);

    ASSERT_EQ(alice_trades.size(), 1);
    ASSERT_EQ(bob_trades.size(), 1);

    EXPECT_EQ(alice_trades[0], trade_id);

    EXPECT_EQ(bob_trades[0], trade_id);

    Order sell_order;

    EXPECT_TRUE(processor.get_order(sell_result.order_id, sell_order));

    EXPECT_EQ(sell_order.qty_remaining, 20);

    EXPECT_EQ(sell_order.status, OrderStatus::PARTIAL);

    // A fully filled order is terminal and cannot be cancelled.
    ProcessResult cancel_filled = processor.handle_cancel(bob, buy_result.order_id);

    EXPECT_EQ(cancel_filled.outcome, RequestOutcome::ALREADY_TERMINAL);

    // Alice can cancel the remaining quantity of her order.
    ProcessResult cancel_rest = processor.handle_cancel(alice, sell_result.order_id);

    EXPECT_EQ(cancel_rest.outcome, RequestOutcome::SUCCESS);
}

TEST_F(FullFlowTest, MultipleUsersComplexTrading) {
    std::vector<uint64_t> users;

    for (int i = 0; i < 5; ++i) {
        users.push_back(user_book.register_user("user" + std::to_string(i), "pass"));
    }

    std::vector<ProcessResult> sell_results;

    sell_results.push_back(processor.handle_new_order(users[0], Side::SELL, 100, 10, 1));

    sell_results.push_back(processor.handle_new_order(users[1], Side::SELL, 101, 15, 1));

    sell_results.push_back(processor.handle_new_order(users[2], Side::SELL, 102, 20, 1));

    // The BUY order sweeps all three price levels. Total available liquidity
    // is 45 units, so five units remain on the incoming order.
    ProcessResult big_buy = processor.handle_new_order(users[3], Side::BUY, 105, 50, 1);

    EXPECT_EQ(big_buy.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(big_buy.status, OrderStatus::PARTIAL);

    EXPECT_EQ(big_buy.qty_filled, 45);
    EXPECT_EQ(big_buy.qty_remaining, 5);

    ASSERT_EQ(big_buy.trade_ids.size(), 3);

    // Trades must execute from the best ask upward, preserving
    // price-time priority across multiple price levels.
    Trade trade1;
    Trade trade2;
    Trade trade3;

    EXPECT_TRUE(processor.get_trade(big_buy.trade_ids[0], trade1));

    EXPECT_TRUE(processor.get_trade(big_buy.trade_ids[1], trade2));

    EXPECT_TRUE(processor.get_trade(big_buy.trade_ids[2], trade3));

    EXPECT_EQ(trade1.price, 100);
    EXPECT_EQ(trade2.price, 101);
    EXPECT_EQ(trade3.price, 102);

    // Fully filled resting orders are terminal.
    ProcessResult cancel = processor.handle_cancel(users[2], sell_results[2].order_id);

    EXPECT_EQ(cancel.outcome, RequestOutcome::ALREADY_TERMINAL);
}

TEST_F(FullFlowTest, ErrorRecovery) {
    const uint64_t user = user_book.register_user("test", "pass");

    ProcessResult invalid_price = processor.handle_new_order(user, Side::BUY, 0, 10, 1);

    EXPECT_EQ(invalid_price.outcome, RequestOutcome::INVALID_INPUT);

    ProcessResult invalid_quantity = processor.handle_new_order(user, Side::BUY, 100, 0, 2);

    EXPECT_EQ(invalid_quantity.outcome, RequestOutcome::INVALID_INPUT);

    // Invalid requests must not prevent subsequent valid operations.
    ProcessResult valid = processor.handle_new_order(user, Side::BUY, 100, 10, 3);

    EXPECT_EQ(valid.outcome, RequestOutcome::SUCCESS);

    const uint64_t other_user = user_book.register_user("other", "pass");

    ProcessResult unauthorized = processor.handle_cancel(other_user, valid.order_id);

    EXPECT_EQ(unauthorized.outcome, RequestOutcome::UNAUTHORIZED);

    ProcessResult cancel = processor.handle_cancel(user, valid.order_id);

    EXPECT_EQ(cancel.outcome, RequestOutcome::SUCCESS);
}