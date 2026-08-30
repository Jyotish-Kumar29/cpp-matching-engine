#pragma once

#include <Types.hpp>
#include <cstdint>
#include <unordered_map>

class TradeBook {
public:
    TradeBook();
    uint64_t add(Trade trade);
    bool exists(uint64_t trade_id);
    Trade& get(uint64_t trade_id);

private:
    // Trade storage indexed by server-assigned trade ID.
    std::unordered_map<uint64_t, Trade> trade_map;

    // Next server-assigned trade ID.
    uint64_t next_trade_id;
};