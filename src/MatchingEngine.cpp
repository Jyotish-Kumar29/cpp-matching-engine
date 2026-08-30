#include <MatchingEngine.hpp>

template <typename PriceBook>
static void match_against(
    Order& new_order, PriceBook& resting_book, bool new_order_is_buy, OrderBook& order_book,
    TradeBook& trade_book, std::vector<uint64_t>& trade_ids,
    std::unordered_map<uint64_t, std::list<uint64_t>::iterator>& order_location) {
    for (auto it = resting_book.begin(); it != resting_book.end();) {
        auto& [level_price, order_list] = *it;

        if (new_order.qty_remaining == 0) {
            break;
        }

        const bool crosses =
            new_order_is_buy ? (level_price <= new_order.price) : (level_price >= new_order.price);

        if (!crosses) {
            break;
        }

        // Walk the price level with an iterator instead of always popping
        // the front, so a self-trade can be skipped in place while orders
        // behind it are still matched in arrival order.
        auto order_it = order_list.begin();

        while (order_it != order_list.end()) {
            if (new_order.qty_remaining == 0) {
                break;
            }

            const uint64_t resting_order_id = *order_it;

            if (!order_book.exists(resting_order_id)) {
                order_it = order_list.erase(order_it);
                continue;
            }

            Order& resting_order = order_book.get(resting_order_id);

            if (resting_order.qty_remaining == 0) {
                order_it = order_list.erase(order_it);
                continue;
            }

            // Self-trade prevention: never match an order against another
            // resting order from the same user. Leave both orders intact
            // and continue matching against the next resting order.
            if (resting_order.user_id == new_order.user_id) {
                ++order_it;
                continue;
            }

            const uint64_t filled_qty =
                std::min(new_order.qty_remaining, resting_order.qty_remaining);

            Trade new_trade{};
            new_trade.buy_order_id = new_order_is_buy ? new_order.order_id : resting_order.order_id;
            new_trade.sell_order_id =
                new_order_is_buy ? resting_order.order_id : new_order.order_id;
            new_trade.price = resting_order.price;
            new_trade.quantity = filled_qty;
            new_trade.timestamp = PreciseTime::clock::now();

            trade_ids.push_back(trade_book.add(new_trade));

            order_book.reduce_remaining(resting_order_id, filled_qty);
            order_book.reduce_remaining(new_order.order_id, filled_qty);

            order_book.update_status(resting_order_id, resting_order.qty_remaining == 0
                                                           ? OrderStatus::FILLED
                                                           : OrderStatus::PARTIAL);

            if (resting_order.qty_remaining == 0) {
                order_it = order_list.erase(order_it);
                order_location.erase(resting_order_id);
            } else {
                ++order_it;
            }
        }

        if (order_list.empty()) {
            it = resting_book.erase(it);
        } else {
            ++it;
        }
    }
}

void MatchingEngine::process_new_order(Order& new_order, OrderBook& order_book,
                                       TradeBook& trade_book,
                                       std::vector<uint64_t>& happened_trade_ids) {
    if (new_order.side == Side::BUY) {
        match_against(new_order, asks, true, order_book, trade_book, happened_trade_ids,
                      order_location);

        if (new_order.qty_remaining > 0) {
            bids[new_order.price].push_back(new_order.order_id);

            order_location[new_order.order_id] = std::prev(bids[new_order.price].end());

            new_order.status = new_order.qty_original == new_order.qty_remaining
                                   ? OrderStatus::NEW
                                   : OrderStatus::PARTIAL;
        } else {
            new_order.status = OrderStatus::FILLED;
        }

    } else if (new_order.side == Side::SELL) {
        match_against(new_order, bids, false, order_book, trade_book, happened_trade_ids,
                      order_location);

        if (new_order.qty_remaining > 0) {
            asks[new_order.price].push_back(new_order.order_id);

            order_location[new_order.order_id] = std::prev(asks[new_order.price].end());

            new_order.status = new_order.qty_original == new_order.qty_remaining
                                   ? OrderStatus::NEW
                                   : OrderStatus::PARTIAL;
        } else {
            new_order.status = OrderStatus::FILLED;
        }
    }
}

RequestOutcome MatchingEngine::cancel_order(uint64_t order_id, OrderBook& order_book) {
    if (!order_book.exists(order_id)) {
        return RequestOutcome::NOT_FOUND;
    }

    Order& order = order_book.get(order_id);

    if (order.status == OrderStatus::FILLED || order.status == OrderStatus::CANCELLED) {
        return RequestOutcome::ALREADY_TERMINAL;
    }

    // order_location maps an order directly to its position in the
    // price-level list, avoiding a full order-book scan.
    auto order_location_it = order_location.find(order_id);

    if (order_location_it == order_location.end()) {
        return RequestOutcome::NOT_FOUND;
    }

    if (order.side == Side::BUY) {
        auto price_it = bids.find(order.price);

        if (price_it != bids.end()) {
            price_it->second.erase(order_location_it->second);

            if (price_it->second.empty()) {
                bids.erase(price_it);
            }
        }

    } else if (order.side == Side::SELL) {
        auto price_it = asks.find(order.price);

        if (price_it != asks.end()) {
            price_it->second.erase(order_location_it->second);

            if (price_it->second.empty()) {
                asks.erase(price_it);
            }
        }
    }

    order_location.erase(order_location_it);
    order_book.update_status(order_id, OrderStatus::CANCELLED);

    return RequestOutcome::SUCCESS;
}