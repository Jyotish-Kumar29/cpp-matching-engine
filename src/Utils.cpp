#include <Types.hpp>
#include <Utils.hpp>
#include <charconv>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <vector>

std::string_view next_field(std::string_view& sv) {
    const size_t pos = sv.find('|');

    const std::string_view field = (pos == std::string_view::npos) ? sv : sv.substr(0, pos);

    sv = (pos == std::string_view::npos) ? std::string_view{} : sv.substr(pos + 1);

    return field;
}

bool parse_uint64(std::string_view field, uint64_t& out, std::string& error_reason) {
    if (field.empty()) {
        error_reason = "EMPTY_FIELD";
        return false;
    }

    if (field[0] == '-') {
        error_reason = "NEGATIVE_NOT_ALLOWED";
        return false;
    }

    if (field[0] == '+') {
        error_reason = "PLUS_SIGN_NOT_ALLOWED";
        return false;
    }

    auto [ptr, ec] = std::from_chars(field.data(), field.data() + field.size(), out);

    if (ec == std::errc::invalid_argument) {
        error_reason = "NOT_A_NUMBER";
        return false;
    }

    if (ec == std::errc::result_out_of_range) {
        error_reason = "NUMBER_TOO_LARGE";
        return false;
    }

    if (ptr != field.data() + field.size()) {
        error_reason = "TRAILING_JUNK";
        return false;
    }

    return true;
}

std::string join_vector(const std::vector<uint64_t>& vec) {
    if (vec.empty()) {
        return "";
    }

    std::ostringstream oss;
    oss << vec[0];

    for (size_t i = 1; i < vec.size(); ++i) {
        oss << '|' << vec[i];
    }

    return oss.str();
}

std::string order_status_to_string(OrderStatus status) {
    switch (status) {
        case OrderStatus::NEW:
            return "NEW";

        case OrderStatus::PARTIAL:
            return "PARTIAL";

        case OrderStatus::FILLED:
            return "FILLED";

        case OrderStatus::CANCELLED:
            return "CANCELLED";

        case OrderStatus::REJECTED:
            return "REJECTED";

        default:
            return "UNKNOWN";
    }
}

std::string timestamp_to_string(PreciseTime timestamp) {
    const std::time_t given_time = std::chrono::system_clock::to_time_t(timestamp);

    std::tm tm{};

    // localtime_r is the POSIX thread-safe variant of localtime().
    localtime_r(&given_time, &tm);

    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");

    return oss.str();
}

std::string trim_newline(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
        s.pop_back();
    }

    return s;
}