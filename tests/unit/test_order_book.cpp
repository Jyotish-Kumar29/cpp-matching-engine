#include <gtest/gtest.h>

#include <OrderBook.hpp>

class OrderBookTest : public ::testing::Test {
protected:
    OrderBook order_book;
};

TEST_F(OrderBookTest, AddOrderAssignsSequentialIds) {
    Order order1(1, 100, Side::BUY, 50, 10, OrderStatus::NEW);

    Order order2(2, 101, Side::SELL, 55, 20, OrderStatus::NEW);

    const uint64_t id1 = order_book.add(order1);

    const uint64_t id2 = order_book.add(order2);

    EXPECT_EQ(id1, 1);
    EXPECT_EQ(id2, 2);
    EXPECT_TRUE(order_book.exists(id1));
    EXPECT_TRUE(order_book.exists(id2));
}

TEST_F(OrderBookTest, GetOrderReturnsCorrectData) {
    Order order(42, 777, Side::BUY, 100, 50, OrderStatus::NEW);

    const uint64_t id = order_book.add(order);

    Order& retrieved = order_book.get(id);

    EXPECT_EQ(retrieved.user_id, 42);
    EXPECT_EQ(retrieved.client_order_id, 777);
    EXPECT_EQ(retrieved.side, Side::BUY);
    EXPECT_EQ(retrieved.price, 100);
    EXPECT_EQ(retrieved.qty_original, 50);
    EXPECT_EQ(retrieved.qty_remaining, 50);
    EXPECT_EQ(retrieved.status, OrderStatus::NEW);
}

TEST_F(OrderBookTest, ReduceRemainingDecreasesQuantity) {
    Order order(1, 1, Side::BUY, 100, 100, OrderStatus::NEW);

    const uint64_t id = order_book.add(order);

    order_book.reduce_remaining(id, 30);

    EXPECT_EQ(order_book.get(id).qty_remaining, 70);

    order_book.reduce_remaining(id, 70);

    EXPECT_EQ(order_book.get(id).qty_remaining, 0);
}

TEST_F(OrderBookTest, ReduceRemainingDoesNotGoNegative) {
    Order order(1, 1, Side::BUY, 100, 50, OrderStatus::NEW);

    const uint64_t id = order_book.add(order);

    // Reducing by more than the remaining quantity must clamp at zero.
    order_book.reduce_remaining(id, 100);

    EXPECT_EQ(order_book.get(id).qty_remaining, 0);
}

TEST_F(OrderBookTest, UpdateStatusChangesOrderStatus) {
    Order order(1, 1, Side::BUY, 100, 50, OrderStatus::NEW);

    const uint64_t id = order_book.add(order);

    order_book.update_status(id, OrderStatus::FILLED);

    EXPECT_EQ(order_book.get(id).status, OrderStatus::FILLED);

    order_book.update_status(id, OrderStatus::CANCELLED);

    EXPECT_EQ(order_book.get(id).status, OrderStatus::CANCELLED);
}

TEST_F(OrderBookTest, GetUserIdReturnsCorrectUser) {
    Order order(99, 1, Side::BUY, 100, 10, OrderStatus::NEW);

    const uint64_t id = order_book.add(order);

    EXPECT_EQ(order_book.get_user_id(id), 99);
}

TEST_F(OrderBookTest, GetUserIdForNonexistentOrder) { EXPECT_EQ(order_book.get_user_id(999), 0); }

TEST_F(OrderBookTest, ExistsReturnsFalseForNonexistent) {
    EXPECT_FALSE(order_book.exists(1));

    EXPECT_FALSE(order_book.exists(1000));
}

TEST_F(OrderBookTest, HandlesManyOrders) {
    for (int i = 0; i < 1000; ++i) {
        Order order(i, i, Side::BUY, 100 + i, 10, OrderStatus::NEW);

        const uint64_t id = order_book.add(order);

        EXPECT_EQ(id, static_cast<uint64_t>(i + 1));
    }

    EXPECT_TRUE(order_book.exists(1));

    EXPECT_TRUE(order_book.exists(500));

    EXPECT_TRUE(order_book.exists(1000));
}