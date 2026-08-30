#pragma once

#include <OrderBook.hpp>
#include <TradeBook.hpp>
#include <Types.hpp>
#include <list>
#include <map>
#include <unordered_map>

class MatchingEngine {
public:
    void process_new_order(Order& new_order, OrderBook& order_book, TradeBook& trade_book,
                           std::vector<uint64_t>& happened_trade_ids);

    RequestOutcome cancel_order(uint64_t order_id, OrderBook& order_book);

private:
    // Price levels maintain price-time priority:
    //   asks: lowest price first
    //   bids:  highest price first
    //
    // Each price level stores order IDs in arrival order.
    std::map<uint64_t, std::list<uint64_t>> asks;
    std::map<uint64_t, std::list<uint64_t>, std::greater<uint64_t>> bids;

    // Maps an order ID to its position in the corresponding price-level list,
    // allowing cancellation without scanning the entire order book.
    std::unordered_map<uint64_t, std::list<uint64_t>::iterator> order_location;
};