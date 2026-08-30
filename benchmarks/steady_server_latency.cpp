// steady_server_latency.cpp
//
// Whole-server TCP latency benchmark in warm/steady-state mode.
//
// For each tier, the server is first populated with the requested number of
// deliberately non-crossing resting orders. Setup is excluded from latency
// measurements.
//
// After setup, the same randomized mixed workload used by cold_server_latency
// is executed and each request is timed independently.
//
// The order book is allowed to evolve during measurement. A tier therefore
// represents a starting state of approximately N resting orders under the
// mixed workload, not a book that remains exactly N orders throughout.
//
// Workload configurations are supplied through run_benchmark().
//
// main() is intentionally limited to selecting workload configurations.
// Core and server implementation files are not modified by this benchmark.
//
// Example:
//
//   run_benchmark({20, 20, 15, 25, 15, 3, 2});
//   run_benchmark({25, 25, 15, 25, 10, 0, 0});

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using Clock = std::chrono::steady_clock;

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

constexpr std::array<uint64_t, 6> kTiers = {100, 1000, 10000, 100000, 1000000, 10000000};

constexpr size_t kMaxResponseBytes = 64ULL * 1024ULL * 1024ULL;

// -----------------------------------------------------------------------------
// Workload operations
// -----------------------------------------------------------------------------

enum class Op : int {
    NEW_BUY = 0,
    NEW_SELL,
    CANCEL,
    GET_ORDER,
    GET_TRADE,
    GET_MY_ORDERS,
    GET_MY_TRADES
};

// Updated by run_benchmark() for each workload configuration.
std::array<double, 7> kOpWeights{};

// -----------------------------------------------------------------------------
// Measurement workload price model
// -----------------------------------------------------------------------------

// Passive prices are placed away from the synthetic market center.
//
// Aggressive prices are placed through the opposite side of the synthetic
// spread when possible, producing both resting and matching activity.

constexpr uint64_t kPassiveBuyMin = 95;
constexpr uint64_t kPassiveBuyMax = 99;

constexpr uint64_t kPassiveSellMin = 101;
constexpr uint64_t kPassiveSellMax = 105;

constexpr uint64_t kAggressiveBuyMin = 101;
constexpr uint64_t kAggressiveBuyMax = 105;

constexpr uint64_t kAggressiveSellMin = 95;
constexpr uint64_t kAggressiveSellMax = 99;

constexpr uint64_t kMinQty = 1;
constexpr uint64_t kMaxQty = 10;

constexpr double kAggressiveNewProbability = 0.35;

// -----------------------------------------------------------------------------
// Setup prices
// -----------------------------------------------------------------------------

// Setup orders are deliberately separated so that they cannot cross:
//
//   BUY  @ 90
//   SELL @ 110
//
// Therefore every accepted setup order remains resting and the starting
// order-book size corresponds to the requested tier.

constexpr uint64_t kSetupBuyPrice = 90;
constexpr uint64_t kSetupSellPrice = 110;

// -----------------------------------------------------------------------------
// Response parsing
// -----------------------------------------------------------------------------

struct ParsedAck {
    bool ok = false;
    uint64_t client_order_id = 0;
    uint64_t order_id = 0;
    uint64_t qty_filled = 0;
    uint64_t qty_remaining = 0;
};

struct Sample {
    double latency_us = 0.0;
};

// -----------------------------------------------------------------------------
// Setup state
// -----------------------------------------------------------------------------

struct SetupState {
    uint64_t accepted_orders = 0;
    uint64_t next_client_order_id = 1;
    bool next_is_buy = true;
};

// -----------------------------------------------------------------------------
// Networking
// -----------------------------------------------------------------------------

int connect_to_server(const std::string& host, uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        return -1;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);

    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
        close(fd);
        return -1;
    }

    return fd;
}

bool send_all(int fd, std::string_view data) {
    size_t sent_total = 0;

    while (sent_total < data.size()) {
        ssize_t sent = send(fd, data.data() + sent_total, data.size() - sent_total, MSG_NOSIGNAL);

        if (sent > 0) {
            sent_total += static_cast<size_t>(sent);
            continue;
        }

        if (sent < 0 && errno == EINTR) {
            continue;
        }

        return false;
    }

    return true;
}

// Receives one complete newline-terminated response.
//
// The timer in the measurement path stops when '\n' is received, so the
// measured interval covers the complete client/server request-response path.
bool receive_line(int fd, std::string& response) {
    response.clear();
    response.reserve(256);

    char buffer[4096];

    while (response.size() <= kMaxResponseBytes) {
        ssize_t received = recv(fd, buffer, sizeof(buffer), 0);

        if (received > 0) {
            response.append(buffer, static_cast<size_t>(received));

            if (response.find('\n') != std::string::npos) {
                return true;
            }

            continue;
        }

        if (received < 0 && errno == EINTR) {
            continue;
        }

        return false;
    }

    return false;
}

// -----------------------------------------------------------------------------
// Parsing
// -----------------------------------------------------------------------------

std::vector<std::string_view> split_pipe(std::string_view line) {
    std::vector<std::string_view> fields;

    size_t start = 0;

    while (start <= line.size()) {
        size_t pos = line.find('|', start);

        if (pos == std::string_view::npos) {
            fields.push_back(line.substr(start));
            break;
        }

        fields.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }

    return fields;
}

bool parse_u64(std::string_view text, uint64_t& out) {
    if (text.empty()) {
        return false;
    }

    uint64_t value = 0;

    for (char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }

        const uint64_t digit = static_cast<uint64_t>(c - '0');

        if (value > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
            return false;
        }

        value = value * 10 + digit;
    }

    out = value;
    return true;
}

ParsedAck parse_ack(std::string_view response) {
    ParsedAck ack;

    if (response.rfind("ACK|", 0) != 0) {
        return ack;
    }

    size_t nl = response.find('\n');

    if (nl != std::string_view::npos) {
        response = response.substr(0, nl);
    }

    auto fields = split_pipe(response);

    if (fields.size() < 6) {
        return ack;
    }

    if (!parse_u64(fields[1], ack.client_order_id) || !parse_u64(fields[2], ack.order_id) ||
        !parse_u64(fields[4], ack.qty_filled) || !parse_u64(fields[5], ack.qty_remaining)) {
        return ack;
    }

    ack.ok = true;
    return ack;
}

// -----------------------------------------------------------------------------
// Registration
// -----------------------------------------------------------------------------

bool register_user(int fd, const std::string& username, uint64_t& out_user_id) {
    std::string request = "REGISTER|" + username + "|pass\n";

    if (!send_all(fd, request)) {
        return false;
    }

    std::string response;

    if (!receive_line(fd, response)) {
        return false;
    }

    if (response.rfind("REGISTER_OK|", 0) != 0) {
        return false;
    }

    std::string_view sv(response);
    sv.remove_prefix(std::strlen("REGISTER_OK|"));

    size_t nl = sv.find('\n');

    if (nl != std::string_view::npos) {
        sv = sv.substr(0, nl);
    }

    return parse_u64(sv, out_user_id) && out_user_id != 0;
}

// -----------------------------------------------------------------------------
// Formatting
// -----------------------------------------------------------------------------

std::string format_commas(uint64_t value) {
    std::string digits = std::to_string(value);
    std::string out;

    int since_comma = 0;

    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (since_comma == 3) {
            out.push_back(',');
            since_comma = 0;
        }

        out.push_back(*it);
        ++since_comma;
    }

    std::reverse(out.begin(), out.end());

    return out;
}

// -----------------------------------------------------------------------------
// Statistics
// -----------------------------------------------------------------------------

double percentile(const std::vector<Sample>& sorted, double p) {
    if (sorted.empty()) {
        return 0.0;
    }

    const size_t index = static_cast<size_t>(p * static_cast<double>(sorted.size() - 1));

    return sorted[index].latency_us;
}

struct Stats {
    double avg = 0.0;
    double median = 0.0;
    double p90 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double p999 = 0.0;
    double p9999 = 0.0;
    double max = 0.0;
};

Stats compute_stats(std::vector<Sample>& values) {
    Stats stats;

    if (values.empty()) {
        return stats;
    }

    std::sort(values.begin(), values.end(),
              [](const Sample& a, const Sample& b) { return a.latency_us < b.latency_us; });

    for (const auto& sample : values) {
        stats.avg += sample.latency_us;
    }

    stats.avg /= static_cast<double>(values.size());

    stats.median = percentile(values, 0.50);
    stats.p90 = percentile(values, 0.90);
    stats.p95 = percentile(values, 0.95);
    stats.p99 = percentile(values, 0.99);
    stats.p999 = percentile(values, 0.999);
    stats.p9999 = percentile(values, 0.9999);
    stats.max = values.back().latency_us;

    return stats;
}

void print_latency_row(const std::string& label, std::vector<Sample>& values) {
    constexpr int kLabelWidth = 22;
    constexpr int kColWidth = 13;

    std::cout << std::left << std::setw(kLabelWidth) << label;

    if (values.empty()) {
        std::cout << "(no samples)\n";
        return;
    }

    Stats stats = compute_stats(values);

    std::cout << std::right << std::setw(kColWidth) << values.size() << std::fixed
              << std::setprecision(3) << std::setw(kColWidth) << stats.avg << std::setw(kColWidth)
              << stats.median << std::setw(kColWidth) << stats.p90 << std::setw(kColWidth)
              << stats.p95 << std::setw(kColWidth) << stats.p99 << std::setw(kColWidth)
              << stats.p999 << std::setw(kColWidth) << stats.p9999 << std::setw(kColWidth)
              << stats.max << '\n';
}

void print_header(const std::string& title, const std::string& first_column) {
    constexpr int kLabelWidth = 22;
    constexpr int kColWidth = 13;

    std::cout << '\n' << title << '\n';

    std::cout << std::left << std::setw(kLabelWidth) << first_column << std::right
              << std::setw(kColWidth) << "Samples" << std::setw(kColWidth) << "Avg (us)"
              << std::setw(kColWidth) << "Median (us)" << std::setw(kColWidth) << "p90 (us)"
              << std::setw(kColWidth) << "p95 (us)" << std::setw(kColWidth) << "p99 (us)"
              << std::setw(kColWidth) << "p99.9 (us)" << std::setw(kColWidth) << "p99.99 (us)"
              << std::setw(kColWidth) << "Max (us)" << '\n';

    std::cout << std::string(kLabelWidth + kColWidth * 9, '-') << '\n';
}

// -----------------------------------------------------------------------------
// Random workload helpers
// -----------------------------------------------------------------------------

template <typename RNG>
uint64_t random_qty(RNG& rng) {
    std::uniform_int_distribution<uint64_t> dist(kMinQty, kMaxQty);

    return dist(rng);
}

template <typename RNG>
uint64_t random_measurement_price(RNG& rng, bool is_buy) {
    std::bernoulli_distribution aggressive(kAggressiveNewProbability);

    if (aggressive(rng)) {
        if (is_buy) {
            std::uniform_int_distribution<uint64_t> dist(kAggressiveBuyMin, kAggressiveBuyMax);

            return dist(rng);
        }

        std::uniform_int_distribution<uint64_t> dist(kAggressiveSellMin, kAggressiveSellMax);

        return dist(rng);
    }

    if (is_buy) {
        std::uniform_int_distribution<uint64_t> dist(kPassiveBuyMin, kPassiveBuyMax);

        return dist(rng);
    }

    std::uniform_int_distribution<uint64_t> dist(kPassiveSellMin, kPassiveSellMax);

    return dist(rng);
}

// -----------------------------------------------------------------------------
// Workload operation selection
// -----------------------------------------------------------------------------

template <typename RNG>
Op choose_operation(RNG& rng, const std::vector<uint64_t>& known_order_ids) {
    std::discrete_distribution<int> distribution(kOpWeights.begin(), kOpWeights.end());

    Op op = static_cast<Op>(distribution(rng));

    // CANCEL requires a locally known resting order. Use GET_ORDER as the
    // fallback instead of GET_MY_ORDERS, whose response can be very large
    // and may intentionally have zero workload weight.
    if (op == Op::CANCEL && known_order_ids.empty()) {
        op = Op::GET_ORDER;
    }

    return op;
}

// -----------------------------------------------------------------------------
// Build measurement request
// -----------------------------------------------------------------------------

template <typename RNG>
bool build_request(Op& op, RNG& rng, uint64_t& next_client_order_id,
                   const std::vector<uint64_t>& known_order_ids, std::string& request) {
    op = choose_operation(rng, known_order_ids);

    switch (op) {
        case Op::NEW_BUY:
        case Op::NEW_SELL: {
            const bool is_buy = (op == Op::NEW_BUY);

            const uint64_t price = random_measurement_price(rng, is_buy);

            const uint64_t qty = random_qty(rng);

            const uint64_t client_order_id = next_client_order_id++;

            request = "NEW|" + std::string(is_buy ? "BUY|" : "SELL|") + std::to_string(price) +
                      "|" + std::to_string(qty) + "|" + std::to_string(client_order_id) + "\n";

            return true;
        }

        case Op::CANCEL: {
            std::uniform_int_distribution<size_t> dist(0, known_order_ids.size() - 1);

            const uint64_t order_id = known_order_ids[dist(rng)];

            request = "CANCEL|" + std::to_string(order_id) + "\n";

            return true;
        }

        case Op::GET_ORDER: {
            // Includes both likely hits and misses.
            std::uniform_int_distribution<uint64_t> dist(
                1, std::max<uint64_t>(1, next_client_order_id + 1000));

            request = "GET_ORDER|" + std::to_string(dist(rng)) + "\n";

            return true;
        }

        case Op::GET_TRADE: {
            // Includes valid and non-existent IDs.
            std::uniform_int_distribution<uint64_t> dist(
                1, std::max<uint64_t>(1, next_client_order_id));

            request = "GET_TRADE|" + std::to_string(dist(rng)) + "\n";

            return true;
        }

        case Op::GET_MY_ORDERS:
            request = "GET_MY_ORDERS\n";
            return true;

        case Op::GET_MY_TRADES:
            request = "GET_MY_TRADES\n";
            return true;
    }

    return false;
}

// -----------------------------------------------------------------------------
// Update local known-order state
// -----------------------------------------------------------------------------

// Client-side state used to generate meaningful CANCEL requests without
// repeatedly requesting the full order list.
void refresh_known_orders(std::string_view response, std::vector<uint64_t>& known_order_ids) {
    size_t nl = response.find('\n');

    if (nl != std::string_view::npos) {
        response = response.substr(0, nl);
    }

    if (response.rfind("ORDER_LIST|", 0) != 0) {
        return;
    }

    auto fields = split_pipe(response);

    known_order_ids.clear();

    for (size_t i = 2; i < fields.size(); ++i) {
        uint64_t id = 0;

        if (parse_u64(fields[i], id) && id != 0) {
            known_order_ids.push_back(id);
        }
    }
}

// -----------------------------------------------------------------------------
// Run one measured request
// -----------------------------------------------------------------------------

bool run_one_measurement(int fd, std::mt19937_64& rng, uint64_t& next_client_order_id,
                         std::vector<uint64_t>& known_order_ids, double& out_micros) {
    Op op;
    std::string request;

    if (!build_request(op, rng, next_client_order_id, known_order_ids, request)) {
        return false;
    }

    // Request construction is intentionally excluded from the measurement.
    //
    // Measured interval:
    //
    // send()
    //   -> TCP / kernel
    //   -> server receive / epoll / parsing / processing
    //   -> response generation / send()
    //   -> TCP / kernel
    //   -> complete newline-terminated response received
    const auto start = Clock::now();

    if (!send_all(fd, request)) {
        return false;
    }

    std::string response;

    if (!receive_line(fd, response)) {
        return false;
    }

    const auto end = Clock::now();

    out_micros = std::chrono::duration<double, std::micro>(end - start).count();

    // Update local client state only after timing has completed.
    if (op == Op::NEW_BUY || op == Op::NEW_SELL) {
        ParsedAck ack = parse_ack(response);

        if (ack.ok && ack.qty_remaining > 0 && ack.order_id != 0) {
            known_order_ids.push_back(ack.order_id);
        }
    } else if (op == Op::CANCEL) {
        if (response.rfind("CANCEL_OK", 0) == 0 || response.rfind("CANCELLED", 0) == 0) {
            size_t nl = response.find('\n');

            std::string_view line = (nl == std::string::npos)
                                        ? std::string_view(response)
                                        : std::string_view(response).substr(0, nl);

            auto fields = split_pipe(line);

            if (fields.size() >= 2) {
                uint64_t canceled_id = 0;

                if (parse_u64(fields[1], canceled_id)) {
                    auto it =
                        std::find(known_order_ids.begin(), known_order_ids.end(), canceled_id);

                    if (it != known_order_ids.end()) {
                        known_order_ids.erase(it);
                    }
                }
            }
        } else if (known_order_ids.size() > 1024) {
            // Prevent stale client-side cancellation state from growing
            // indefinitely after an unexpected cancellation response.
            known_order_ids.clear();
        }
    } else if (op == Op::GET_MY_ORDERS) {
        refresh_known_orders(response, known_order_ids);
    }

    return true;
}

// -----------------------------------------------------------------------------
// Grow the live order book to the requested size
// -----------------------------------------------------------------------------

// Setup is deliberately separate from the measurement workload.
//
// Every setup order is either:
//   BUY  @ 90
//   SELL @ 110
//
// so setup orders cannot cross and remain resting. This makes the requested
// starting tier correspond to the number of live resting setup orders.

bool grow_book(int fd, uint64_t count, SetupState& state, size_t batch_size) {
    std::string batch_request;
    std::string recv_buf;
    char io_buf[65536];

    uint64_t remaining = count;

    while (remaining > 0) {
        const size_t this_batch = static_cast<size_t>(std::min<uint64_t>(batch_size, remaining));

        batch_request.clear();
        batch_request.reserve(this_batch * 48);

        for (size_t i = 0; i < this_batch; ++i) {
            const bool is_buy = state.next_is_buy;

            const uint64_t price = is_buy ? kSetupBuyPrice : kSetupSellPrice;

            batch_request += "NEW|";
            batch_request += is_buy ? "BUY|" : "SELL|";
            batch_request += std::to_string(price);
            batch_request += "|1|";
            batch_request += std::to_string(state.next_client_order_id++);
            batch_request += '\n';

            state.next_is_buy = !state.next_is_buy;
        }

        if (!send_all(fd, batch_request)) {
            return false;
        }

        size_t lines_seen = 0;

        while (lines_seen < this_batch) {
            size_t pos;

            while (lines_seen < this_batch && (pos = recv_buf.find('\n')) != std::string::npos) {
                std::string_view line(recv_buf.data(), pos);

                ParsedAck ack = parse_ack(line);

                if (ack.ok && ack.qty_remaining == 1) {
                    ++state.accepted_orders;
                } else {
                    // Setup is constructed so every order must remain
                    // resting. Do not silently count a failed setup.
                    return false;
                }

                recv_buf.erase(0, pos + 1);

                ++lines_seen;
            }

            if (lines_seen < this_batch) {
                ssize_t received = recv(fd, io_buf, sizeof(io_buf), 0);

                if (received <= 0) {
                    return false;
                }

                recv_buf.append(io_buf, static_cast<size_t>(received));
            }
        }

        remaining -= this_batch;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Measure one tier
// -----------------------------------------------------------------------------

// Each measurement worker has its own TCP connection, user, RNG, and local
// known-order state. Warmup requests are excluded from the reported samples.
//
// The same randomized workload is used by cold_server_latency.
bool measure_tier(const std::string& host, uint16_t port, uint64_t samples_per_tier,
                  uint64_t warmup_per_tier, uint64_t rng_seed, int tier_index, int num_connections,
                  std::vector<Sample>& output) {
    output.clear();
    output.reserve(static_cast<size_t>(samples_per_tier));

    std::vector<std::thread> workers;
    std::mutex output_mutex;
    std::atomic<bool> failed{false};
    std::atomic<uint64_t> completed_samples{0};

    const int workers_count = std::max(1, num_connections);

    const uint64_t total_samples = samples_per_tier;

    auto worker = [&](int worker_index) {
        int fd = connect_to_server(host, port);

        if (fd < 0) {
            failed.store(true, std::memory_order_relaxed);
            return;
        }

        uint64_t user_id = 0;

        if (!register_user(fd,
                           "steady_bench_user_" + std::to_string(tier_index) + "_" +
                               std::to_string(worker_index),
                           user_id)) {
            failed.store(true, std::memory_order_relaxed);

            close(fd);
            return;
        }

        std::mt19937_64 rng(rng_seed +
                            0x9E3779B97F4A7C15ULL * static_cast<uint64_t>(tier_index + 1) +
                            static_cast<uint64_t>(worker_index));

        uint64_t next_client_order_id = 1;

        std::vector<uint64_t> known_order_ids;
        known_order_ids.reserve(256);

        // Warmup requests exercise the server before samples are collected.
        const uint64_t local_warmup =
            warmup_per_tier / static_cast<uint64_t>(workers_count) +
            (static_cast<uint64_t>(worker_index) <
                     warmup_per_tier % static_cast<uint64_t>(workers_count)
                 ? 1
                 : 0);

        for (uint64_t i = 0; i < local_warmup; ++i) {
            if (failed.load(std::memory_order_relaxed)) {
                break;
            }

            double ignored_latency = 0.0;

            if (!run_one_measurement(fd, rng, next_client_order_id, known_order_ids,
                                     ignored_latency)) {
                failed.store(true, std::memory_order_relaxed);

                break;
            }
        }

        const uint64_t base = total_samples / static_cast<uint64_t>(workers_count);

        const uint64_t remainder = total_samples % static_cast<uint64_t>(workers_count);

        const uint64_t local_sample_count =
            base + (static_cast<uint64_t>(worker_index) < remainder ? 1 : 0);

        std::vector<Sample> local_samples;
        local_samples.reserve(static_cast<size_t>(local_sample_count));

        for (uint64_t i = 0; i < local_sample_count; ++i) {
            if (failed.load(std::memory_order_relaxed)) {
                break;
            }

            double latency_us = 0.0;

            if (!run_one_measurement(fd, rng, next_client_order_id, known_order_ids, latency_us)) {
                failed.store(true, std::memory_order_relaxed);

                break;
            }

            local_samples.push_back({latency_us});

            completed_samples.fetch_add(1, std::memory_order_relaxed);
        }

        {
            std::lock_guard<std::mutex> lock(output_mutex);

            output.insert(output.end(), local_samples.begin(), local_samples.end());
        }

        close(fd);
    };

    workers.reserve(static_cast<size_t>(workers_count));

    for (int i = 0; i < workers_count; ++i) {
        workers.emplace_back(worker, i);
    }

    for (auto& thread : workers) {
        thread.join();
    }

    if (failed.load(std::memory_order_relaxed) ||
        completed_samples.load(std::memory_order_relaxed) != total_samples) {
        std::cerr << "Measurement failed at tier " << format_commas(kTiers[tier_index])
                  << "; collected " << completed_samples.load() << " / " << total_samples
                  << " samples.\n";

        return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Default benchmark configuration
// -----------------------------------------------------------------------------

const std::string host = "127.0.0.1";

constexpr uint16_t port = 8080;

constexpr uint64_t samples_per_tier = 5000;
constexpr uint64_t warmup_per_tier = 200;
constexpr uint64_t rng_seed = 42;

constexpr int max_tier_index = 5;

constexpr size_t growth_batch_size = 2000;

constexpr int num_connections = 8;

// -----------------------------------------------------------------------------
// Workload validation
// -----------------------------------------------------------------------------

bool validate_workload(const std::array<double, 7>& weights) {
    constexpr double kExpectedTotal = 100.0;
    constexpr double kEpsilon = 1e-9;

    double total = 0.0;

    for (double weight : weights) {
        if (weight < 0.0) {
            std::cerr << "ERROR: workload weight cannot "
                         "be negative.\n";

            return false;
        }

        total += weight;
    }

    if (std::abs(total - kExpectedTotal) > kEpsilon) {
        std::cerr << "ERROR: workload weights must sum "
                     "to 100%. Current total = "
                  << total << "%\n";

        return false;
    }

    return true;
}

// -----------------------------------------------------------------------------
// Print benchmark configuration
// -----------------------------------------------------------------------------

void print_benchmark_configuration() {
    std::cout << "\n==================================================\n"
              << "RUNNING WARM / STEADY-STATE LATENCY BENCHMARK\n"
              << "==================================================\n";

    std::cout << "Target: " << host << ':' << port << '\n';

    std::cout << "State sizes: ";

    for (int i = 0; i <= max_tier_index; ++i) {
        std::cout << format_commas(kTiers[i]) << (i < max_tier_index ? ", " : "\n");
    }

    std::cout << "Samples per tier: " << format_commas(samples_per_tier) << '\n';

    std::cout << "Warmup per tier: " << format_commas(warmup_per_tier) << '\n';

    std::cout << "Measurement connections: " << num_connections << '\n';

    std::cout << "Setup book: alternating "
                 "BUY@90 / SELL@110\n";

    std::cout << "Setup orders are non-crossing and "
                 "remain resting.\n";

    std::cout << "Aggressive NEW probability: " << kAggressiveNewProbability * 100.0 << "%\n";

    std::cout << "\nMeasurement workload weights:\n"
              << "  NEW_BUY       = " << kOpWeights[0] << "%\n"
              << "  NEW_SELL      = " << kOpWeights[1] << "%\n"
              << "  CANCEL        = " << kOpWeights[2] << "%\n"
              << "  GET_ORDER     = " << kOpWeights[3] << "%\n"
              << "  GET_TRADE     = " << kOpWeights[4] << "%\n"
              << "  GET_MY_ORDERS = " << kOpWeights[5] << "%\n"
              << "  GET_MY_TRADES = " << kOpWeights[6] << "%\n"
              << "  TOTAL         = 100%\n";
}

// -----------------------------------------------------------------------------
// Run one complete benchmark configuration
// -----------------------------------------------------------------------------

void run_benchmark(const std::array<double, 7>& weights) {
    kOpWeights = weights;

    if (!validate_workload(kOpWeights)) {
        return;
    }

    print_benchmark_configuration();

    int growth_fd = connect_to_server(host, port);

    if (growth_fd < 0) {
        std::cerr << "Failed to connect for setup.\n";
        return;
    }

    uint64_t growth_user_id = 0;

    if (!register_user(growth_fd, "steady_growth_user", growth_user_id)) {
        std::cerr << "Failed to register growth user.\n";

        close(growth_fd);
        return;
    }

    SetupState setup;

    std::vector<std::pair<std::string, std::vector<Sample>>> results;

    results.reserve(static_cast<size_t>(max_tier_index + 1));

    for (int tier = 0; tier <= max_tier_index; ++tier) {
        const uint64_t target = kTiers[tier];

        if (setup.accepted_orders < target) {
            const uint64_t to_grow = target - setup.accepted_orders;

            std::cout << "  Growing book from " << format_commas(setup.accepted_orders) << " to "
                      << format_commas(target)
                      << " resting orders "
                         "(setup only)...\n";

            if (!grow_book(growth_fd, to_grow, setup, growth_batch_size)) {
                std::cerr << "Book setup failed at tier " << format_commas(target) << '\n';

                close(growth_fd);
                return;
            }
        }

        std::cout << "  Measuring " << format_commas(target) << "-order starting state...\n";

        std::vector<Sample> samples;

        if (!measure_tier(host, port, samples_per_tier, warmup_per_tier, rng_seed, tier,
                          num_connections, samples)) {
            close(growth_fd);
            return;
        }

        results.emplace_back(format_commas(target), std::move(samples));
    }

    close(growth_fd);

    print_header(
        "Warm/steady-state latency "
        "(mixed workload over TCP)",
        "Starting live orders");

    for (auto& [label, samples] : results) {
        print_latency_row(label, samples);
    }
}

// -----------------------------------------------------------------------------
// Main
// -----------------------------------------------------------------------------

int main(int argc, char** argv) {
    std::array<double, 7> weights = {20, 20, 15, 25, 15, 3, 2};

    if (argc != 1 && argc != 8) {
        std::cerr << "Usage: " << argv[0]
                  << " [NEW_BUY NEW_SELL CANCEL GET_ORDER GET_TRADE "
                     "GET_MY_ORDERS GET_MY_TRADES]\n"
                  << "Provide either no percentages "
                     "(uses defaults) or all 7 percentages.\n";

        return 1;
    }

    if (argc == 8) {
        try {
            for (int i = 0; i < 7; ++i) {
                weights[i] = std::stod(argv[i + 1]);
            }
        } catch (const std::exception&) {
            std::cerr << "Error: all workload percentages "
                         "must be valid numbers.\n";

            return 1;
        }
    }

    run_benchmark(weights);
}
