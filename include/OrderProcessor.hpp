#pragma once

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <cstdint>
#include <shared_mutex>

class OrderProcessor {
public:
    OrderProcessor(MatchingEngine& engine, OrderBook& order_book, TradeBook& trade_book,
                   UserBook& user_book);

    ProcessResult handle_new_order(uint64_t user_id, Side side, uint64_t price, uint64_t qty,
                                   uint64_t client_order_id);

    ProcessResult handle_cancel(uint64_t user_id, uint64_t order_id);

    bool get_order(uint64_t order_id, Order& out);

    bool get_trade(uint64_t trade_id, Trade& out);

    std::vector<uint64_t> get_user_orders(uint64_t user_id);

    std::vector<uint64_t> get_user_trades(uint64_t user_id);

private:
    // Serializes mutations to the matching engine and shared order state.
    std::shared_mutex engine_mutex;

    MatchingEngine& engine;
    OrderBook& order_book;
    TradeBook& trade_book;
    UserBook& user_book;
};