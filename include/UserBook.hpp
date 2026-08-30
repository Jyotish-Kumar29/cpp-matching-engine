#pragma once

#include <cstdint>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct UserInfo {
    std::string user_name;

    // Plaintext password storage is intentional for this demo project.
    // Production code should use a salted password-hashing scheme.
    std::string password;

    std::vector<uint64_t> order_ids;
    std::vector<uint64_t> trade_ids;

    UserInfo(std::string user_name_, std::string password_)
        : user_name(std::move(user_name_)), password(std::move(password_)) {}
};

class UserBook {
public:
    UserBook();

    uint64_t register_user(std::string user_name, std::string password);
    bool authenticate_user(uint64_t user_id, const std::string& password);
    void record_order(uint64_t user_id, uint64_t order_id);
    void record_trade(uint64_t user_id, uint64_t trade_id);
    bool exists(uint64_t user_id);
    std::string get_user_name(uint64_t user_id);
    std::vector<uint64_t> get_order_ids(uint64_t user_id);
    std::vector<uint64_t> get_trade_ids(uint64_t user_id);

private:
    std::unordered_map<uint64_t, UserInfo> users_map;
    uint64_t next_user_id;
    std::shared_mutex user_mutex;
};