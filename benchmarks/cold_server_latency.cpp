// cold_server_latency.cpp
//
// Whole-server TCP latency benchmark in cold/growing-state mode.
//
// The server starts empty. Multiple clients continuously send a randomized
// mixed workload. Each request is timed independently from the first send()
// until the complete newline-terminated response is received.
//
// NEW requests use both passive and aggressive prices so the workload contains
// resting orders, matching activity, partial fills, and cancellations.
//
// The reported "order count" is the cumulative number of successfully accepted
// NEW requests, not the number of currently live orders. Exact live-book size
// cannot be inferred reliably by the client once matching and cancellation
// activity begins.
//
// Usage:
//   ./cold_server_latency
//
// Workload percentages are supplied to run_benchmark() by main().
// Benchmark execution, validation, configuration, and output remain outside
// main() so different workload configurations can reuse the same runner.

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
#include <vector>

using Clock = std::chrono::steady_clock;

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

constexpr std::array<uint64_t, 5> kTiers = {100, 1000, 10000, 100000, 1000000};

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
// Synthetic price and quantity model
// -----------------------------------------------------------------------------

// Passive prices are placed away from the synthetic market center so orders
// can rest on the book.
//
// Aggressive prices are placed inside the opposite side of the synthetic
// spread so that available liquidity can be crossed.

constexpr uint64_t kMarketCenter = 100;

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

// Fraction of NEW requests that use aggressive pricing.
constexpr double kAggressiveNewProbability = 0.35;

// -----------------------------------------------------------------------------
// Parsed server responses
// -----------------------------------------------------------------------------

struct ParsedAck {
    bool ok = false;
    uint64_t client_order_id = 0;
    uint64_t order_id = 0;
    uint64_t qty_filled = 0;
    uint64_t qty_remaining = 0;
};

// -----------------------------------------------------------------------------
// Shared state
// -----------------------------------------------------------------------------

struct SharedState {
    std::atomic<uint64_t> accepted_new_orders{0};
    std::atomic<bool> failed{false};
    std::atomic<uint64_t> next_progress_mark{0};

    std::mutex print_mutex;
};

// -----------------------------------------------------------------------------
// Latency sample
// -----------------------------------------------------------------------------

struct Sample {
    double latency_us = 0.0;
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

// Receives one newline-terminated protocol response.
//
// The latency measurement ends when the complete response becomes available
// to the benchmark client.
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
// Parsing helpers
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

std::string range_label(uint64_t lo, uint64_t hi) {
    if (lo == 0) {
        return "0-" + format_commas(hi);
    }

    return format_commas(lo) + "-" + format_commas(hi);
}

// -----------------------------------------------------------------------------
// Latency statistics
// -----------------------------------------------------------------------------

double percentile(const std::vector<Sample>& values, double p) {
    if (values.empty()) {
        return 0.0;
    }

    const size_t index = static_cast<size_t>(p * static_cast<double>(values.size() - 1));

    return values[index].latency_us;
}

void print_latency_row(const std::string& label, const std::vector<Sample>& values) {
    constexpr int kLabelWidth = 22;
    constexpr int kColWidth = 13;

    std::cout << std::left << std::setw(kLabelWidth) << label;

    if (values.empty()) {
        std::cout << "(no samples)\n";
        return;
    }

    std::vector<Sample> sorted = values;

    std::sort(sorted.begin(), sorted.end(),
              [](const Sample& a, const Sample& b) { return a.latency_us < b.latency_us; });

    double avg = 0.0;

    for (const Sample& sample : sorted) {
        avg += sample.latency_us;
    }

    avg /= static_cast<double>(sorted.size());

    std::cout << std::right << std::setw(kColWidth) << sorted.size() << std::fixed
              << std::setprecision(3) << std::setw(kColWidth) << avg << std::setw(kColWidth)
              << percentile(sorted, 0.50) << std::setw(kColWidth) << percentile(sorted, 0.90)
              << std::setw(kColWidth) << percentile(sorted, 0.95) << std::setw(kColWidth)
              << percentile(sorted, 0.99) << std::setw(kColWidth) << percentile(sorted, 0.999)
              << std::setw(kColWidth) << percentile(sorted, 0.9999) << std::setw(kColWidth)
              << sorted.back().latency_us << '\n';
}

void print_table_header(const std::string& title) {
    constexpr int kLabelWidth = 22;
    constexpr int kColWidth = 13;

    std::cout << '\n' << title << "\n";

    std::cout << std::left << std::setw(kLabelWidth) << "Cumulative NEW range" << std::right
              << std::setw(kColWidth) << "Samples" << std::setw(kColWidth) << "Avg (us)"
              << std::setw(kColWidth) << "Median (us)" << std::setw(kColWidth) << "p90 (us)"
              << std::setw(kColWidth) << "p95 (us)" << std::setw(kColWidth) << "p99 (us)"
              << std::setw(kColWidth) << "p99.9 (us)" << std::setw(kColWidth) << "p99.99 (us)"
              << std::setw(kColWidth) << "Max (us)" << '\n';

    std::cout << std::string(kLabelWidth + kColWidth * 9, '-') << '\n';
}

// -----------------------------------------------------------------------------
// Random workload generation
// -----------------------------------------------------------------------------

template <typename RNG>
uint64_t random_qty(RNG& rng) {
    std::uniform_int_distribution<uint64_t> dist(kMinQty, kMaxQty);

    return dist(rng);
}

template <typename RNG>
uint64_t random_passive_or_aggressive_price(RNG& rng, bool is_buy) {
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

    // CANCEL requires a locally known resting order. Fall back to a point
    // lookup instead of changing the workload into GET_MY_ORDERS, whose
    // response may be very large and may intentionally have zero weight.
    if (op == Op::CANCEL && known_order_ids.empty()) {
        op = Op::GET_ORDER;
    }

    return op;
}

// -----------------------------------------------------------------------------
// Build one request
// -----------------------------------------------------------------------------

template <typename RNG>
bool build_request(Op& op, RNG& rng, uint64_t& next_client_order_id,
                   const std::vector<uint64_t>& known_order_ids, std::string& request) {
    op = choose_operation(rng, known_order_ids);

    switch (op) {
        case Op::NEW_BUY:
        case Op::NEW_SELL: {
            const bool is_buy = (op == Op::NEW_BUY);

            const uint64_t price = random_passive_or_aggressive_price(rng, is_buy);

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
            // Deliberately use a broad ID range to produce both hits and misses.
            std::uniform_int_distribution<uint64_t> dist(
                1, std::max<uint64_t>(1, next_client_order_id + 1000));

            request = "GET_ORDER|" + std::to_string(dist(rng)) + "\n";

            return true;
        }

        case Op::GET_TRADE: {
            // The range includes non-existent trade IDs as well as possible hits.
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
// Track locally known resting orders
// -----------------------------------------------------------------------------

// Client-side state used to generate meaningful CANCEL requests without
// repeatedly issuing a potentially large GET_MY_ORDERS request.
//
// An order is tracked only when its ACK reports remaining resting quantity.
void update_known_orders_from_my_orders(std::string_view response,
                                        std::vector<uint64_t>& known_order_ids) {
    size_t nl = response.find('\n');

    if (nl != std::string_view::npos) {
        response = response.substr(0, nl);
    }

    if (response.rfind("ORDER_LIST|", 0) != 0) {
        return;
    }

    auto fields = split_pipe(response);

    if (fields.size() < 2) {
        return;
    }

    known_order_ids.clear();

    for (size_t i = 2; i < fields.size(); ++i) {
        uint64_t id = 0;

        if (parse_u64(fields[i], id) && id != 0) {
            known_order_ids.push_back(id);
        }
    }
}

// -----------------------------------------------------------------------------
// Run one timed request
// -----------------------------------------------------------------------------

bool run_one_request(int fd, Op& op, std::mt19937_64& rng, uint64_t& next_client_order_id,
                     std::vector<uint64_t>& known_order_ids, double& out_micros) {
    std::string request;

    if (!build_request(op, rng, next_client_order_id, known_order_ids, request)) {
        return false;
    }

    // Request generation is outside the timed region.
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

    // Update client-side state only after timing has completed.
    if (op == Op::NEW_BUY || op == Op::NEW_SELL) {
        ParsedAck ack = parse_ack(response);

        if (ack.ok && ack.qty_remaining > 0 && ack.order_id != 0) {
            known_order_ids.push_back(ack.order_id);
        }
    } else if (op == Op::CANCEL) {
        if (response.rfind("CANCEL_OK", 0) == 0 || response.rfind("CANCELLED", 0) == 0) {
            size_t nl = response.find('\n');

            std::string_view line = (nl == std::string_view::npos)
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
        } else {
            // Prevent stale client-side state from growing indefinitely if
            // the server returns an unexpected cancellation response.
            if (known_order_ids.size() > 1024) {
                known_order_ids.clear();
            }
        }
    } else if (op == Op::GET_MY_ORDERS) {
        update_known_orders_from_my_orders(response, known_order_ids);
    }

    return true;
}

// -----------------------------------------------------------------------------
// Worker thread
// -----------------------------------------------------------------------------

void worker_thread(const std::string& host, uint16_t port, int worker_index, uint64_t rng_seed,
                   uint64_t target, uint64_t progress_every, SharedState& shared,
                   std::array<std::vector<Sample>, 6>& out_buckets, int max_tier_index) {
    int fd = connect_to_server(host, port);

    if (fd < 0) {
        std::lock_guard<std::mutex> lock(shared.print_mutex);

        std::cerr << "[worker " << worker_index << "] failed to connect.\n";

        shared.failed.store(true, std::memory_order_relaxed);

        return;
    }

    uint64_t user_id = 0;

    if (!register_user(fd, "cold_bench_user_" + std::to_string(worker_index), user_id)) {
        std::lock_guard<std::mutex> lock(shared.print_mutex);

        std::cerr << "[worker " << worker_index << "] REGISTER failed.\n";

        shared.failed.store(true, std::memory_order_relaxed);

        close(fd);
        return;
    }

    std::mt19937_64 rng(rng_seed + static_cast<uint64_t>(worker_index));

    uint64_t next_client_order_id = 1;

    std::vector<uint64_t> known_order_ids;
    known_order_ids.reserve(256);

    while (!shared.failed.load(std::memory_order_relaxed)) {
        const uint64_t accepted_now = shared.accepted_new_orders.load(std::memory_order_relaxed);

        if (accepted_now >= target) {
            break;
        }

        Op op = Op::GET_ORDER;
        double latency_us = 0.0;

        if (!run_one_request(fd, op, rng, next_client_order_id, known_order_ids, latency_us)) {
            std::lock_guard<std::mutex> lock(shared.print_mutex);

            std::cerr << "[worker " << worker_index << "] request failed.\n";

            shared.failed.store(true, std::memory_order_relaxed);

            break;
        }

        uint64_t order_count_after = accepted_now;

        if (op == Op::NEW_BUY || op == Op::NEW_SELL) {
            order_count_after =
                shared.accepted_new_orders.fetch_add(1, std::memory_order_relaxed) + 1;
        } else {
            order_count_after = shared.accepted_new_orders.load(std::memory_order_relaxed);
        }

        int bucket = 0;

        while (bucket < max_tier_index && order_count_after > kTiers[bucket]) {
            ++bucket;
        }

        out_buckets[static_cast<size_t>(bucket)].push_back({latency_us});

        if (progress_every > 0) {
            uint64_t mark = shared.next_progress_mark.load(std::memory_order_relaxed);

            if (order_count_after >= mark) {
                if (shared.next_progress_mark.compare_exchange_strong(mark, mark + progress_every,
                                                                      std::memory_order_relaxed)) {
                    std::lock_guard<std::mutex> lock(shared.print_mutex);

                    std::cout << "  ...reached " << format_commas(order_count_after)
                              << " accepted NEW orders\n";
                }
            }
        }
    }

    close(fd);
}

// -----------------------------------------------------------------------------
// Run cold-state benchmark
// -----------------------------------------------------------------------------

void run_cold_state(const std::string& host, uint16_t port, uint64_t rng_seed, int max_tier_index,
                    uint64_t progress_every, int num_connections) {
    std::cout << "\n=== Cold-state whole-server latency ===\n"
              << "Randomized mixed workload, " << num_connections << " concurrent connections, "
              << "one request at a time per connection\n"
              << "NEW requests contain both passive and aggressive "
                 "prices to create resting and matching activity.\n"
              << "Order ranges are cumulative accepted NEW requests, "
                 "not live-book size.\n";

    const uint64_t target = kTiers[max_tier_index];

    SharedState shared;

    shared.next_progress_mark.store(
        progress_every > 0 ? progress_every : std::numeric_limits<uint64_t>::max(),
        std::memory_order_relaxed);

    std::vector<std::array<std::vector<Sample>, 6>> per_thread_buckets(
        static_cast<size_t>(num_connections));

    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(num_connections));

    const auto wall_start = Clock::now();

    for (int i = 0; i < num_connections; ++i) {
        threads.emplace_back(worker_thread, host, port, i, rng_seed, target, progress_every,
                             std::ref(shared), std::ref(per_thread_buckets[static_cast<size_t>(i)]),
                             max_tier_index);
    }

    for (auto& thread : threads) {
        thread.join();
    }

    const auto wall_end = Clock::now();

    std::array<std::vector<Sample>, 6> merged;

    for (auto& worker_buckets : per_thread_buckets) {
        for (int i = 0; i <= max_tier_index; ++i) {
            auto& dst = merged[static_cast<size_t>(i)];

            auto& src = worker_buckets[static_cast<size_t>(i)];

            dst.insert(dst.end(), src.begin(), src.end());
        }
    }

    if (shared.failed.load(std::memory_order_relaxed)) {
        std::cerr << "One or more workers failed; "
                     "results below are partial.\n";
    }

    print_table_header("Cold-state latency (mixed workload over TCP)");

    for (int i = 0; i <= max_tier_index; ++i) {
        const uint64_t lo = (i == 0) ? 0 : kTiers[i - 1] + 1;

        print_latency_row(range_label(lo, kTiers[i]), merged[static_cast<size_t>(i)]);
    }

    const double wall_seconds = std::chrono::duration<double>(wall_end - wall_start).count();

    uint64_t total_samples = 0;

    for (int i = 0; i <= max_tier_index; ++i) {
        total_samples += merged[static_cast<size_t>(i)].size();
    }

    std::cout << "\nWall clock: " << std::fixed << std::setprecision(1) << wall_seconds
              << "s, measured requests: " << format_commas(total_samples) << " ("
              << format_commas(static_cast<uint64_t>(total_samples / std::max(wall_seconds, 0.001)))
              << " req/s)\n";
}

// -----------------------------------------------------------------------------
// Benchmark configuration
// -----------------------------------------------------------------------------

const std::string host = "127.0.0.1";
constexpr uint16_t port = 8080;

constexpr int max_tier_index = 4;
constexpr uint64_t rng_seed = 42;
constexpr uint64_t progress_every = 100000;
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
              << "RUNNING COLD-STATE LATENCY BENCHMARK\n"
              << "==================================================\n";

    std::cout << "Target: " << host << ':' << port << '\n';

    std::cout << "Tiers: ";

    for (int i = 0; i <= max_tier_index; ++i) {
        std::cout << format_commas(kTiers[i]) << (i < max_tier_index ? ", " : "\n");
    }

    std::cout << "Connections: " << num_connections << '\n';

    std::cout << "RNG seed: " << rng_seed << '\n';

    std::cout << "Progress every: " << format_commas(progress_every) << " accepted NEW orders\n";

    std::cout << "Aggressive NEW probability: " << (kAggressiveNewProbability * 100.0) << "%\n";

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
// Run one benchmark configuration
// -----------------------------------------------------------------------------

void run_benchmark(const std::array<double, 7>& weights) {
    kOpWeights = weights;

    if (!validate_workload(kOpWeights)) {
        return;
    }

    print_benchmark_configuration();

    run_cold_state(host, port, rng_seed, max_tier_index, progress_every, num_connections);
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