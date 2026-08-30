#include <OrderProcessor.hpp>
#include <mutex>

OrderProcessor::OrderProcessor(MatchingEngine& engine_, OrderBook& order_book_,
                               TradeBook& trade_book_, UserBook& user_book_)
    : engine(engine_), order_book(order_book_), trade_book(trade_book_), user_book(user_book_) {}

ProcessResult OrderProcessor::handle_new_order(uint64_t user_id, Side side, uint64_t price,
                                               uint64_t qty, uint64_t client_order_id) {
    ProcessResult result;

    if (qty == 0 || price == 0) {
        result.outcome = RequestOutcome::INVALID_INPUT;
        result.status = OrderStatus::REJECTED;
        result.reject_reason = qty == 0 ? "Qty must be > 0" : "Price must be > 0";
        return result;
    }

    if (!user_book.exists(user_id)) {
        result.outcome = RequestOutcome::INVALID_INPUT;
        result.status = OrderStatus::REJECTED;
        result.reject_reason = "Unknown user";
        return result;
    }

    Order new_order(user_id, client_order_id, side, price, qty, OrderStatus::NEW);

    std::vector<uint64_t> trade_ids;
    uint64_t new_order_id;

    // Serialize mutations to the matching engine and shared order/trade state.
    {
        std::unique_lock<std::shared_mutex> lock(engine_mutex);

        new_order_id = order_book.add(new_order);

        engine.process_new_order(order_book.get(new_order_id), order_book, trade_book, trade_ids);

        for (uint64_t trade_id : trade_ids) {
            Trade& trade = trade_book.get(trade_id);

            user_book.record_trade(order_book.get_user_id(trade.buy_order_id), trade_id);

            user_book.record_trade(order_book.get_user_id(trade.sell_order_id), trade_id);
        }

        user_book.record_order(user_id, new_order_id);

        Order& processed_order = order_book.get(new_order_id);

        result.order_id = new_order_id;
        result.status = processed_order.status;
        result.qty_filled = processed_order.qty_original - processed_order.qty_remaining;
        result.qty_remaining = processed_order.qty_remaining;
        result.trade_ids = trade_ids;
        result.outcome = RequestOutcome::SUCCESS;
    }

    return result;
}

ProcessResult OrderProcessor::handle_cancel(uint64_t user_id, uint64_t order_id) {
    ProcessResult result(order_id);

    std::unique_lock<std::shared_mutex> lock(engine_mutex);

    if (!order_book.exists(order_id)) {
        result.outcome = RequestOutcome::NOT_FOUND;
        result.reject_reason = "Order not found.";
        return result;
    }

    Order& order = order_book.get(order_id);

    if (order.user_id != user_id) {
        result.outcome = RequestOutcome::UNAUTHORIZED;
        result.reject_reason = "User is trying to delete other user's order.";
        return result;
    }

    result.outcome = engine.cancel_order(order_id, order_book);

    if (result.outcome == RequestOutcome::SUCCESS) {
        result.status = OrderStatus::CANCELLED;
    } else if (result.outcome == RequestOutcome::ALREADY_TERMINAL) {
        result.status = order.status;
        result.reject_reason = "Already filled or cancelled.";
    } else if (result.outcome == RequestOutcome::NOT_FOUND) {
        result.reject_reason = "Not found";
    }

    return result;
}

bool OrderProcessor::get_order(uint64_t order_id, Order& out) {
    std::shared_lock<std::shared_mutex> lock(engine_mutex);

    if (!order_book.exists(order_id)) {
        return false;
    }

    out = order_book.get(order_id);
    return true;
}

bool OrderProcessor::get_trade(uint64_t trade_id, Trade& out) {
    std::shared_lock<std::shared_mutex> lock(engine_mutex);

    if (!trade_book.exists(trade_id)) {
        return false;
    }

    out = trade_book.get(trade_id);
    return true;
}

std::vector<uint64_t> OrderProcessor::get_user_orders(uint64_t user_id) {
    std::shared_lock<std::shared_mutex> lock(engine_mutex);
    return user_book.get_order_ids(user_id);
}

std::vector<uint64_t> OrderProcessor::get_user_trades(uint64_t user_id) {
    std::shared_lock<std::shared_mutex> lock(engine_mutex);
    return user_book.get_trade_ids(user_id);
}
