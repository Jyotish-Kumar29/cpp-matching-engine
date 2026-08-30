#include <TradeBook.hpp>

TradeBook::TradeBook() : next_trade_id(1) {}

uint64_t TradeBook::add(Trade trade) {
    trade.trade_id = next_trade_id++;
    trade_map.emplace(trade.trade_id, trade);
    return trade.trade_id;
}

bool TradeBook::exists(uint64_t trade_id) { return trade_map.find(trade_id) != trade_map.end(); }

Trade& TradeBook::get(uint64_t trade_id) { return trade_map.at(trade_id); }