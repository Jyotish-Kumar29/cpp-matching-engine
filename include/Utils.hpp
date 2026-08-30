#pragma once

#include <Types.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

std::string_view next_field(std::string_view& sv);
bool parse_uint64(std::string_view field, uint64_t& out, std::string& error_reason);
std::string join_vector(const std::vector<uint64_t>& vec);
std::string timestamp_to_string(PreciseTime timestamp);
std::string order_status_to_string(OrderStatus status);
std::string trim_newline(std::string s);