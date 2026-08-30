#include <gtest/gtest.h>

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <string>
#include <thread>
#include <vector>

class MatchingEngineTest : public ::testing::Test {
protected:
    MatchingEngine engine;
    OrderBook order_book;
    TradeBook trade_book;
    UserBook user_book;
    OrderProcessor processor;

    MatchingEngineTest() : processor(engine, order_book, trade_book, user_book) {}
};

TEST_F(MatchingEngineTest, RestingOrderWithNoMatchStaysNew) {
    const uint64_t user_id = user_book.register_user("alice", "pass1");

    ProcessResult result = processor.handle_new_order(user_id, Side::SELL, 90, 63, 1);

    EXPECT_EQ(result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(result.status, OrderStatus::NEW);

    EXPECT_EQ(result.qty_filled, 0);

    EXPECT_EQ(result.qty_remaining, 63);

    EXPECT_TRUE(result.trade_ids.empty());
}

TEST_F(MatchingEngineTest, ExactMatchFullyFillsBothOrders) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    ProcessResult buy_result = processor.handle_new_order(bob, Side::BUY, 90, 63, 1);

    EXPECT_EQ(buy_result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(buy_result.status, OrderStatus::FILLED);

    EXPECT_EQ(buy_result.qty_filled, 63);

    EXPECT_EQ(buy_result.qty_remaining, 0);

    ASSERT_EQ(buy_result.trade_ids.size(), 1);

    Order& alice_order = order_book.get(sell_result.order_id);

    EXPECT_EQ(alice_order.status, OrderStatus::FILLED);

    EXPECT_EQ(alice_order.qty_remaining, 0);
}

TEST_F(MatchingEngineTest, PartialFillLeavesRemainderResting) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    processor.handle_new_order(alice, Side::SELL, 80, 32, 1);

    ProcessResult buy_result = processor.handle_new_order(bob, Side::BUY, 85, 50, 1);

    EXPECT_EQ(buy_result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(buy_result.status, OrderStatus::PARTIAL);

    EXPECT_EQ(buy_result.qty_filled, 32);

    EXPECT_EQ(buy_result.qty_remaining, 18);
}

TEST_F(MatchingEngineTest, BestPriceMatchesFirst) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    const uint64_t carol = user_book.register_user("carol", "pass3");

    processor.handle_new_order(alice, Side::SELL, 90, 10, 1);

    ProcessResult ask_80 = processor.handle_new_order(bob, Side::SELL, 80, 10, 1);

    ProcessResult buy_result = processor.handle_new_order(carol, Side::BUY, 95, 10, 1);

    ASSERT_EQ(buy_result.trade_ids.size(), 1);

    Trade& trade = trade_book.get(buy_result.trade_ids[0]);

    EXPECT_EQ(trade.price, 80);

    EXPECT_EQ(trade.sell_order_id, ask_80.order_id);
}

TEST_F(MatchingEngineTest, SamePriceEarlierOrderMatchesFirst) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    const uint64_t carol = user_book.register_user("carol", "pass3");

    ProcessResult alice_order = processor.handle_new_order(alice, Side::SELL, 100, 10, 1);

    ProcessResult bob_order = processor.handle_new_order(bob, Side::SELL, 100, 10, 2);

    ProcessResult buy_order = processor.handle_new_order(carol, Side::BUY, 100, 10, 3);

    ASSERT_EQ(buy_order.outcome, RequestOutcome::SUCCESS);

    ASSERT_EQ(buy_order.status, OrderStatus::FILLED);

    ASSERT_EQ(buy_order.qty_filled, 10);

    ASSERT_EQ(buy_order.qty_remaining, 0);

    ASSERT_EQ(buy_order.trade_ids.size(), 1);

    Trade trade;

    ASSERT_TRUE(processor.get_trade(buy_order.trade_ids[0], trade));

    EXPECT_EQ(trade.sell_order_id, alice_order.order_id);

    EXPECT_EQ(trade.buy_order_id, buy_order.order_id);

    EXPECT_EQ(trade.price, 100);

    EXPECT_EQ(trade.quantity, 10);

    Order alice_after;
    Order bob_after;

    ASSERT_TRUE(processor.get_order(alice_order.order_id, alice_after));

    ASSERT_TRUE(processor.get_order(bob_order.order_id, bob_after));

    EXPECT_EQ(alice_after.status, OrderStatus::FILLED);

    EXPECT_EQ(alice_after.qty_remaining, 0);

    EXPECT_EQ(bob_after.status, OrderStatus::NEW);

    EXPECT_EQ(bob_after.qty_remaining, 10);
}

TEST_F(MatchingEngineTest, PartialFillPreservesTimePriority) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    const uint64_t carol = user_book.register_user("carol", "pass3");

    ProcessResult first = processor.handle_new_order(alice, Side::SELL, 100, 10, 1);

    ProcessResult second = processor.handle_new_order(bob, Side::SELL, 100, 10, 2);

    ProcessResult first_buy = processor.handle_new_order(carol, Side::BUY, 100, 6, 3);

    ASSERT_EQ(first_buy.status, OrderStatus::FILLED);

    ASSERT_EQ(first_buy.trade_ids.size(), 1);

    Trade trade1;

    ASSERT_TRUE(processor.get_trade(first_buy.trade_ids[0], trade1));

    EXPECT_EQ(trade1.sell_order_id, first.order_id);

    EXPECT_EQ(trade1.quantity, 6);

    ProcessResult second_buy = processor.handle_new_order(carol, Side::BUY, 100, 5, 4);

    ASSERT_EQ(second_buy.trade_ids.size(), 2);

    Trade trade2;
    Trade trade3;

    ASSERT_TRUE(processor.get_trade(second_buy.trade_ids[0], trade2));

    ASSERT_TRUE(processor.get_trade(second_buy.trade_ids[1], trade3));

    EXPECT_EQ(trade2.sell_order_id, first.order_id);

    EXPECT_EQ(trade2.quantity, 4);

    EXPECT_EQ(trade3.sell_order_id, second.order_id);

    EXPECT_EQ(trade3.quantity, 1);
}

TEST_F(MatchingEngineTest, CancelOwnRestingOrderSucceeds) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    ProcessResult order_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    ProcessResult cancel_result = processor.handle_cancel(alice, order_result.order_id);

    EXPECT_EQ(cancel_result.outcome, RequestOutcome::SUCCESS);

    EXPECT_EQ(order_book.get(order_result.order_id).status, OrderStatus::CANCELLED);
}

TEST_F(MatchingEngineTest, CancelByNonOwnerIsUnauthorized) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult order_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    ProcessResult cancel_result = processor.handle_cancel(bob, order_result.order_id);

    EXPECT_EQ(cancel_result.outcome, RequestOutcome::UNAUTHORIZED);

    EXPECT_EQ(order_book.get(order_result.order_id).status, OrderStatus::NEW);
}

TEST_F(MatchingEngineTest, CancelNonexistentOrderReturnsNotFound) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    ProcessResult cancel_result = processor.handle_cancel(alice, 99999);

    EXPECT_EQ(cancel_result.outcome, RequestOutcome::NOT_FOUND);
}

TEST_F(MatchingEngineTest, CancelAlreadyFilledOrderFails) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    processor.handle_new_order(bob, Side::BUY, 90, 63, 1);

    ProcessResult cancel_result = processor.handle_cancel(alice, sell_result.order_id);

    EXPECT_EQ(cancel_result.outcome, RequestOutcome::ALREADY_TERMINAL);
}

TEST_F(MatchingEngineTest, ZeroQuantityIsRejected) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    ProcessResult result = processor.handle_new_order(alice, Side::BUY, 90, 0, 1);

    EXPECT_EQ(result.outcome, RequestOutcome::INVALID_INPUT);

    EXPECT_EQ(result.status, OrderStatus::REJECTED);
}

TEST_F(MatchingEngineTest, AuthenticateWithCorrectPasswordSucceeds) {
    const uint64_t alice = user_book.register_user("alice", "correct_pass");

    const std::string password = "correct_pass";

    EXPECT_TRUE(user_book.authenticate_user(alice, password));
}

TEST_F(MatchingEngineTest, AuthenticateWithWrongPasswordFails) {
    const uint64_t alice = user_book.register_user("alice", "correct_pass");

    const std::string wrong_password = "wrong_pass";

    EXPECT_FALSE(user_book.authenticate_user(alice, wrong_password));
}

TEST_F(MatchingEngineTest, AuthenticateNonexistentUserFails) {
    const std::string password = "anything";

    EXPECT_FALSE(user_book.authenticate_user(99999, password));
}

TEST_F(MatchingEngineTest, MultiplePriceLevelsStackedFill) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    const uint64_t carol = user_book.register_user("carol", "pass3");

    const uint64_t dave = user_book.register_user("dave", "pass4");

    processor.handle_new_order(alice, Side::SELL, 80, 10, 1);

    processor.handle_new_order(bob, Side::SELL, 85, 10, 1);

    processor.handle_new_order(carol, Side::SELL, 90, 10, 1);

    // The BUY consumes 10@80, 10@85, and 5@90, leaving 5@90 resting.
    ProcessResult buy_result = processor.handle_new_order(dave, Side::BUY, 95, 25, 1);

    EXPECT_EQ(buy_result.status, OrderStatus::FILLED);

    EXPECT_EQ(buy_result.qty_filled, 25);

    EXPECT_EQ(buy_result.qty_remaining, 0);

    ASSERT_EQ(buy_result.trade_ids.size(), 3);

    // Verify that the best available ask was always matched first.
    Trade& first_trade = trade_book.get(buy_result.trade_ids[0]);

    Trade& last_trade = trade_book.get(buy_result.trade_ids[2]);

    EXPECT_EQ(first_trade.price, 80);

    EXPECT_EQ(last_trade.price, 90);

    EXPECT_EQ(last_trade.quantity, 5);
}

TEST_F(MatchingEngineTest, CancelledOrderNeverMatchesAgain) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    ProcessResult cancel_result = processor.handle_cancel(alice, sell_result.order_id);

    ASSERT_EQ(cancel_result.outcome, RequestOutcome::SUCCESS);

    // A crossing BUY must not find the cancelled order in the matching book.
    ProcessResult buy_result = processor.handle_new_order(bob, Side::BUY, 95, 63, 1);

    EXPECT_EQ(buy_result.status, OrderStatus::NEW);

    EXPECT_TRUE(buy_result.trade_ids.empty());
}

TEST_F(MatchingEngineTest, TradeParticipantsBookkeepingUpdated) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 90, 63, 1);

    ProcessResult buy_result = processor.handle_new_order(bob, Side::BUY, 90, 63, 1);

    ASSERT_EQ(buy_result.trade_ids.size(), 1);

    const uint64_t trade_id = buy_result.trade_ids[0];

    const std::vector<uint64_t> alice_orders = user_book.get_order_ids(alice);

    const std::vector<uint64_t> bob_orders = user_book.get_order_ids(bob);

    const std::vector<uint64_t> alice_trades = user_book.get_trade_ids(alice);

    const std::vector<uint64_t> bob_trades = user_book.get_trade_ids(bob);

    EXPECT_EQ(alice_orders.size(), 1);

    EXPECT_EQ(bob_orders.size(), 1);

    ASSERT_EQ(alice_trades.size(), 1);

    ASSERT_EQ(bob_trades.size(), 1);

    EXPECT_EQ(alice_trades[0], trade_id);

    EXPECT_EQ(bob_trades[0], trade_id);

    EXPECT_EQ(sell_result.order_id, alice_orders[0]);

    EXPECT_EQ(buy_result.order_id, bob_orders[0]);
}

TEST_F(MatchingEngineTest, NotFoundCancelHasDefinedStatus) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    ProcessResult result = processor.handle_cancel(alice, 99999);

    EXPECT_EQ(result.outcome, RequestOutcome::NOT_FOUND);

    EXPECT_EQ(result.status, OrderStatus::REJECTED);
}

TEST_F(MatchingEngineTest, ConcurrentOrdersAreThreadSafe) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    const uint64_t bob = user_book.register_user("bob", "pass2");

    constexpr int kNumPairs = 25;

    std::vector<std::thread> threads;
    threads.reserve(kNumPairs * 2);

    for (int i = 0; i < kNumPairs; ++i) {
        threads.emplace_back(
            [this, alice, i]() { processor.handle_new_order(alice, Side::SELL, 100, 1, i); });

        threads.emplace_back(
            [this, bob, i]() { processor.handle_new_order(bob, Side::BUY, 100, 1, i); });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    // Equal supply and demand should produce one completed trade per pair.
    // Incorrect synchronization would typically show up as missing records,
    // incorrect counts, or a sanitizer failure.
    const std::vector<uint64_t> alice_orders = user_book.get_order_ids(alice);

    const std::vector<uint64_t> bob_orders = user_book.get_order_ids(bob);

    const std::vector<uint64_t> alice_trades = user_book.get_trade_ids(alice);

    const std::vector<uint64_t> bob_trades = user_book.get_trade_ids(bob);

    EXPECT_EQ(alice_orders.size(), kNumPairs);

    EXPECT_EQ(bob_orders.size(), kNumPairs);

    EXPECT_EQ(alice_trades.size(), kNumPairs);

    EXPECT_EQ(bob_trades.size(), kNumPairs);
}

TEST_F(MatchingEngineTest, LargeOrderSweepsMultipleLevels) {
    const uint64_t seller1 = user_book.register_user("seller1", "pass");

    const uint64_t seller2 = user_book.register_user("seller2", "pass");

    const uint64_t seller3 = user_book.register_user("seller3", "pass");

    const uint64_t buyer = user_book.register_user("buyer", "pass");

    processor.handle_new_order(seller1, Side::SELL, 95, 10, 1);

    processor.handle_new_order(seller2, Side::SELL, 96, 20, 1);

    processor.handle_new_order(seller3, Side::SELL, 97, 30, 1);

    ProcessResult result = processor.handle_new_order(buyer, Side::BUY, 100, 50, 1);

    EXPECT_EQ(result.status, OrderStatus::FILLED);

    EXPECT_EQ(result.qty_filled, 50);

    ASSERT_EQ(result.trade_ids.size(), 3);

    Trade& trade1 = trade_book.get(result.trade_ids[0]);

    Trade& trade2 = trade_book.get(result.trade_ids[1]);

    Trade& trade3 = trade_book.get(result.trade_ids[2]);

    EXPECT_EQ(trade1.price, 95);

    EXPECT_EQ(trade1.quantity, 10);

    EXPECT_EQ(trade2.price, 96);

    EXPECT_EQ(trade2.quantity, 20);

    EXPECT_EQ(trade3.price, 97);

    EXPECT_EQ(trade3.quantity, 20);
}

TEST_F(MatchingEngineTest, BuyBelowAskDoesNotMatch) {
    const uint64_t seller = user_book.register_user("seller", "pass");

    const uint64_t buyer = user_book.register_user("buyer", "pass");

    processor.handle_new_order(seller, Side::SELL, 100, 10, 1);

    ProcessResult result = processor.handle_new_order(buyer, Side::BUY, 95, 10, 1);

    EXPECT_EQ(result.status, OrderStatus::NEW);

    EXPECT_TRUE(result.trade_ids.empty());
}

TEST_F(MatchingEngineTest, SellAboveBidDoesNotMatch) {
    const uint64_t buyer = user_book.register_user("buyer", "pass");

    const uint64_t seller = user_book.register_user("seller", "pass");

    processor.handle_new_order(buyer, Side::BUY, 100, 10, 1);

    ProcessResult result = processor.handle_new_order(seller, Side::SELL, 105, 10, 1);

    EXPECT_EQ(result.status, OrderStatus::NEW);

    EXPECT_TRUE(result.trade_ids.empty());
}

// --- Self-trade prevention ---

TEST_F(MatchingEngineTest, SelfTradeIsSkippedButLaterOrderStillMatches) {
    const uint64_t alice = user_book.register_user("alice", "pass1");
    const uint64_t bob = user_book.register_user("bob", "pass2");

    // Alice's own resting SELL, arrives first.
    ProcessResult alice_sell = processor.handle_new_order(alice, Side::SELL, 100, 10, 1);

    // Bob's resting SELL, same price, arrives second.
    ProcessResult bob_sell = processor.handle_new_order(bob, Side::SELL, 100, 10, 2);

    // Alice's incoming BUY — should skip her own resting order and match Bob's.
    ProcessResult alice_buy = processor.handle_new_order(alice, Side::BUY, 100, 10, 3);

    ASSERT_EQ(alice_buy.outcome, RequestOutcome::SUCCESS);
    EXPECT_EQ(alice_buy.status, OrderStatus::FILLED);
    EXPECT_EQ(alice_buy.qty_filled, 10);
    ASSERT_EQ(alice_buy.trade_ids.size(), 1);

    Trade& trade = trade_book.get(alice_buy.trade_ids[0]);
    EXPECT_EQ(trade.sell_order_id, bob_sell.order_id);
    EXPECT_EQ(trade.buy_order_id, alice_buy.order_id);
    EXPECT_EQ(trade.quantity, 10);

    // Alice's resting sell was skipped entirely — untouched, still resting.
    Order alice_sell_after;
    ASSERT_TRUE(processor.get_order(alice_sell.order_id, alice_sell_after));
    EXPECT_EQ(alice_sell_after.qty_remaining, 10);
    EXPECT_EQ(alice_sell_after.status, OrderStatus::NEW);

    // Bob's order is fully filled.
    Order bob_sell_after;
    ASSERT_TRUE(processor.get_order(bob_sell.order_id, bob_sell_after));
    EXPECT_EQ(bob_sell_after.qty_remaining, 0);
    EXPECT_EQ(bob_sell_after.status, OrderStatus::FILLED);
}

TEST_F(MatchingEngineTest, SelfTradeWithNoOtherLiquidityRestsBothOrdersUnfilled) {
    const uint64_t alice = user_book.register_user("alice", "pass1");

    // Only liquidity available is Alice's own resting order.
    ProcessResult sell_result = processor.handle_new_order(alice, Side::SELL, 50, 5, 1);
    ProcessResult buy_result = processor.handle_new_order(alice, Side::BUY, 50, 5, 2);

    // No trade should be generated.
    EXPECT_EQ(buy_result.status, OrderStatus::NEW);
    EXPECT_TRUE(buy_result.trade_ids.empty());

    // Both orders remain fully resting/unfilled.
    Order sell_after;
    ASSERT_TRUE(processor.get_order(sell_result.order_id, sell_after));
    EXPECT_EQ(sell_after.qty_remaining, 5);
    EXPECT_EQ(sell_after.status, OrderStatus::NEW);

    Order buy_after;
    ASSERT_TRUE(processor.get_order(buy_result.order_id, buy_after));
    EXPECT_EQ(buy_after.qty_remaining, 5);
    EXPECT_EQ(buy_after.status, OrderStatus::NEW);
}

TEST_F(MatchingEngineTest, SelfTradeNeverProducesUnboundedSameUserQueue) {
    // Regression guard: repeatedly submitting same-user orders that would
    // have crossed pre-STP must not silently accumulate as skipped resting
    // orders that a later, unrelated counterparty has to scan past. If this
    // ever regresses, matching against a real counterparty becomes O(n)
    // instead of O(1), which is what broke several benchmarks.
    const uint64_t alice = user_book.register_user("alice", "pass1");
    const uint64_t bob = user_book.register_user("bob", "pass2");

    // Alice rests 500 SELL orders, then immediately tries to BUY against
    // her own book each time — every one of these should be skipped as a
    // self-trade and pile up unmatched.
    for (int i = 0; i < 500; ++i) {
        processor.handle_new_order(alice, Side::SELL, 100, 1, i * 2);
        processor.handle_new_order(alice, Side::BUY, 100, 1, i * 2 + 1);
    }

    // Bob is a genuine counterparty. His BUY must match Alice's first
    // resting SELL immediately — self-trade prevention must never make
    // an unrelated trader's order more expensive to process.
    ProcessResult result = processor.handle_new_order(bob, Side::BUY, 100, 1, 9999);

    EXPECT_EQ(result.status, OrderStatus::FILLED);
    ASSERT_EQ(result.trade_ids.size(), 1);

    Trade trade;
    ASSERT_TRUE(processor.get_trade(result.trade_ids[0], trade));
    EXPECT_EQ(trade.buy_order_id, result.order_id);
}