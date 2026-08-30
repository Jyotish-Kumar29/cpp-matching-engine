#pragma once

#include <Types.hpp>
#include <cstdint>
#include <unordered_map>

class OrderBook {
public:
    OrderBook();
    uint64_t add(Order order);
    bool exists(uint64_t order_id);
    Order& get(uint64_t order_id);
    uint64_t get_user_id(uint64_t order_id);
    void update_status(uint64_t order_id, OrderStatus status);
    void reduce_remaining(uint64_t order_id, uint64_t filled_quantity);

private:
    // Primary order storage indexed by server-assigned order ID.
    std::unordered_map<uint64_t, Order> order_map;

    // Next server-assigned order ID.
    uint64_t next_order_id;
};