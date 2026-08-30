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

TEST_F(UserBookTest, ConcurrentRegistrations) {
    constexpr int kNumThreads = 10;
    constexpr int kRegistrationsPerThread = 100;

    std::vector<std::thread> threads;
    threads.reserve(kNumThreads);

    std::atomic<int> failures{0};

    for (int thread_id = 0; thread_id < kNumThreads; ++thread_id) {
        threads.emplace_back([&, thread_id]() {
            for (int i = 0; i < kRegistrationsPerThread; ++i) {
                const std::string username =
                    "user_" + std::to_string(thread_id) + "_" + std::to_string(i);

                const uint64_t user_id = user_book.register_user(username, "pass");

                if (!user_book.exists(user_id)) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }

                if (user_book.get_user_name(user_id) != username) {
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

TEST_F(UserBookTest, ConcurrentRecordOrders) {
    const uint64_t user_id = user_book.register_user("alice", "pass");

    constexpr int kNumThreads = 8;
    constexpr int kOrdersPerThread = 1000;

    std::vector<std::thread> threads;
    threads.reserve(kNumThreads);

    for (int thread_id = 0; thread_id < kNumThreads; ++thread_id) {
        threads.emplace_back([&, thread_id]() {
            for (int i = 0; i < kOrdersPerThread; ++i) {
                user_book.record_order(user_id,
                                       static_cast<uint64_t>(thread_id * kOrdersPerThread + i));
            }
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }

    const std::vector<uint64_t> orders = user_book.get_order_ids(user_id);

    EXPECT_EQ(orders.size(), static_cast<size_t>(kNumThreads * kOrdersPerThread));
}