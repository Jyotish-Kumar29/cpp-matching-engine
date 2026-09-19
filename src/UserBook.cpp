#include <UserBook.hpp>

UserBook::UserBook() : next_user_id(1) {}

uint64_t UserBook::register_user(std::string user_name, std::string password) {
    const uint64_t user_id = next_user_id++;

    users_map.emplace(user_id, UserInfo(std::move(user_name), std::move(password)));

    return user_id;
}

bool UserBook::authenticate_user(uint64_t user_id, const std::string& password) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return false;
    }

    return it->second.password == password;
}

void UserBook::record_order(uint64_t user_id, uint64_t order_id) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return;
    }

    it->second.order_ids.push_back(order_id);
}

void UserBook::record_trade(uint64_t user_id, uint64_t trade_id) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return;
    }

    it->second.trade_ids.push_back(trade_id);
}

bool UserBook::exists(uint64_t user_id) { return users_map.find(user_id) != users_map.end(); }

std::string UserBook::get_user_name(uint64_t user_id) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return "";
    }

    return it->second.user_name;
}

std::vector<uint64_t> UserBook::get_order_ids(uint64_t user_id) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return {};
    }

    return it->second.order_ids;
}

std::vector<uint64_t> UserBook::get_trade_ids(uint64_t user_id) {
    auto it = users_map.find(user_id);

    if (it == users_map.end()) {
        return {};
    }

    return it->second.trade_ids;
}