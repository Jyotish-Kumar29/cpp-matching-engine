#include <gtest/gtest.h>

#include <TradeBook.hpp>
#include <cstdint>

class TradeBookTest : public ::testing::Test {
protected:
    TradeBook trade_book;
};

TEST_F(TradeBookTest, AddTradeAssignsSequentialIds) {
    Trade trade1;
    trade1.buy_order_id = 1;
    trade1.sell_order_id = 2;
    trade1.price = 100;
    trade1.quantity = 10;

    Trade trade2;
    trade2.buy_order_id = 3;
    trade2.sell_order_id = 4;
    trade2.price = 105;
    trade2.quantity = 20;

    const uint64_t id1 = trade_book.add(trade1);

    const uint64_t id2 = trade_book.add(trade2);

    EXPECT_EQ(id1, 1);
    EXPECT_EQ(id2, 2);

    EXPECT_TRUE(trade_book.exists(id1));

    EXPECT_TRUE(trade_book.exists(id2));
}

TEST_F(TradeBookTest, GetTradeReturnsCorrectData) {
    Trade trade;
    trade.buy_order_id = 100;
    trade.sell_order_id = 200;
    trade.price = 150;
    trade.quantity = 75;

    const uint64_t id = trade_book.add(trade);

    Trade& retrieved = trade_book.get(id);

    EXPECT_EQ(retrieved.trade_id, id);

    EXPECT_EQ(retrieved.buy_order_id, 100);

    EXPECT_EQ(retrieved.sell_order_id, 200);

    EXPECT_EQ(retrieved.price, 150);

    EXPECT_EQ(retrieved.quantity, 75);
}

TEST_F(TradeBookTest, ExistsReturnsFalseForNonexistent) {
    EXPECT_FALSE(trade_book.exists(1));

    EXPECT_FALSE(trade_book.exists(1000));
}

TEST_F(TradeBookTest, HandlesManyTrades) {
    constexpr int kNumTrades = 1000;

    for (int i = 0; i < kNumTrades; ++i) {
        Trade trade;
        trade.buy_order_id = static_cast<uint64_t>(i * 2);

        trade.sell_order_id = static_cast<uint64_t>(i * 2 + 1);

        trade.price = static_cast<uint64_t>(100 + i);

        trade.quantity = 10;

        const uint64_t id = trade_book.add(trade);

        EXPECT_EQ(id, static_cast<uint64_t>(i + 1));
    }

    EXPECT_TRUE(trade_book.exists(1));

    EXPECT_TRUE(trade_book.exists(500));

    EXPECT_TRUE(trade_book.exists(1000));
}