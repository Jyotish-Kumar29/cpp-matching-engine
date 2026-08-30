#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

using PreciseTime = std::chrono::system_clock::time_point;

enum class Side { BUY, SELL };

enum class OrderStatus { NEW, PARTIAL, FILLED, CANCELLED, REJECTED };

enum class RequestOutcome { SUCCESS, UNAUTHORIZED, NOT_FOUND, ALREADY_TERMINAL, INVALID_INPUT };

struct Order {
    uint64_t order_id;
    uint64_t user_id;
    uint64_t client_order_id;
    Side side;
    uint64_t price;
    uint64_t qty_original;
    uint64_t qty_remaining;
    OrderStatus status;
    PreciseTime timestamp;

    // order_id is assigned by OrderBook; client_order_id is supplied by the client.
    Order(uint64_t user_id_, uint64_t client_order_id_, Side side_, uint64_t price_, uint64_t qty_,
          OrderStatus status_)
        : order_id(0),
          user_id(user_id_),
          client_order_id(client_order_id_),
          side(side_),
          price(price_),
          qty_original(qty_),
          qty_remaining(qty_),
          status(status_),
          timestamp(PreciseTime::clock::now()) {}

    Order()
        : order_id(0),
          user_id(0),
          client_order_id(0),
          side(Side::BUY),
          price(0),
          qty_original(0),
          qty_remaining(0),
          status(OrderStatus::REJECTED),
          timestamp(PreciseTime::clock::now()) {}
};

struct Trade {
    uint64_t trade_id;
    uint64_t buy_order_id;
    uint64_t sell_order_id;
    uint64_t price;
    uint64_t quantity;
    PreciseTime timestamp;

    Trade()
        : trade_id(0),
          buy_order_id(0),
          sell_order_id(0),
          price(0),
          quantity(0),
          timestamp(PreciseTime::clock::now()) {}
};

struct ProcessResult {
    uint64_t order_id;
    RequestOutcome outcome;
    OrderStatus status;
    uint64_t qty_filled;
    uint64_t qty_remaining;
    std::vector<uint64_t> trade_ids;
    std::string reject_reason;

    ProcessResult(uint64_t order_id_ = 0)
        : order_id(order_id_),
          outcome(RequestOutcome::NOT_FOUND),
          status(OrderStatus::REJECTED),
          qty_filled(0),
          qty_remaining(0) {}
};