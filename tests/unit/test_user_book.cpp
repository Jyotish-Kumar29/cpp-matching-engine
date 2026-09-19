#include <gtest/gtest.h>

#include <UserBook.hpp>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

class UserBookTest : public ::testing::Test {
protected:
    UserBook user_book;
};

TEST_F(UserBookTest, RegisterUserAssignsSequentialIds) {
    const uint64_t id1 = user_book.register_user("alice", "pass1");

    const uint64_t id2 = user_book.register_user("bob", "pass2");

    EXPECT_EQ(id1, 1);
    EXPECT_EQ(id2, 2);

    EXPECT_TRUE(user_book.exists(id1));

    EXPECT_TRUE(user_book.exists(id2));
}

TEST_F(UserBookTest, AuthenticateUserWithCorrectPassword) {
    const uint64_t id = user_book.register_user("alice", "correct_pass");

    EXPECT_TRUE(user_book.authenticate_user(id, "correct_pass"));
}

TEST_F(UserBookTest, AuthenticateUserWithWrongPassword) {
    const uint64_t id = user_book.register_user("alice", "correct_pass");

    EXPECT_FALSE(user_book.authenticate_user(id, "wrong_pass"));
}

TEST_F(UserBookTest, AuthenticateNonexistentUser) {
    EXPECT_FALSE(user_book.authenticate_user(999, "any_pass"));
}

TEST_F(UserBookTest, RecordOrderAddsToUserOrders) {
    const uint64_t id = user_book.register_user("alice", "pass");

    user_book.record_order(id, 100);
    user_book.record_order(id, 200);
    user_book.record_order(id, 300);

    const std::vector<uint64_t> orders = user_book.get_order_ids(id);

    ASSERT_EQ(orders.size(), 3);

    EXPECT_EQ(orders[0], 100);

    EXPECT_EQ(orders[1], 200);

    EXPECT_EQ(orders[2], 300);
}

TEST_F(UserBookTest, RecordTradeAddsToUserTrades) {
    const uint64_t id = user_book.register_user("alice", "pass");

    user_book.record_trade(id, 50);
    user_book.record_trade(id, 60);

    const std::vector<uint64_t> trades = user_book.get_trade_ids(id);

    ASSERT_EQ(trades.size(), 2);

    EXPECT_EQ(trades[0], 50);

    EXPECT_EQ(trades[1], 60);
}

TEST_F(UserBookTest, GetUserNameReturnsCorrectName) {
    const uint64_t id = user_book.register_user("charlie", "pass");

    EXPECT_EQ(user_book.get_user_name(id), "charlie");
}

TEST_F(UserBookTest, GetUserNameForNonexistentReturnsEmpty) {
    EXPECT_EQ(user_book.get_user_name(999), "");
}