#include <OrderBook.hpp>

OrderBook::OrderBook() : next_order_id(1) {}

uint64_t OrderBook::add(Order order) {
    order.order_id = next_order_id++;
    order_map.emplace(order.order_id, order);
    return order.order_id;
}

bool OrderBook::exists(uint64_t order_id) { return order_map.find(order_id) != order_map.end(); }

Order& OrderBook::get(uint64_t order_id) { return order_map.at(order_id); }

uint64_t OrderBook::get_user_id(uint64_t order_id) {
    auto it = order_map.find(order_id);
    if (it == order_map.end()) {
        return 0;
    }
    return it->second.user_id;
}

void OrderBook::update_status(uint64_t order_id, OrderStatus status) {
    auto it = order_map.find(order_id);
    if (it == order_map.end()) {
        return;
    }
    it->second.status = status;
}

void OrderBook::reduce_remaining(uint64_t order_id, uint64_t filled_quantity) {
    auto it = order_map.find(order_id);
    if (it == order_map.end()) {
        return;
    }
    if (it->second.qty_remaining >= filled_quantity) {
        it->second.qty_remaining -= filled_quantity;
    } else {
        it->second.qty_remaining = 0;
    }
}