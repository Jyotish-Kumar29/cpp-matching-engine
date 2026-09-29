#pragma once

#include <MatchingEngine.hpp>
#include <OrderBook.hpp>
#include <OrderProcessor.hpp>
#include <TradeBook.hpp>
#include <UserBook.hpp>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

enum class ConnState { AUTH, READY };

struct ClientState {
    std::string read_buf;
    std::string write_buf;
    ConnState state = ConnState::AUTH;
    uint64_t user_id = 0;
    bool pending_close = false;
};

class Server {
private:
    int server_fd;
    int port;
    int epoll_fd;
    int wakeup_fd;

    std::atomic<bool> should_stop{false};

    // Per-connection protocol state and buffered I/O.
    std::unordered_map<int, ClientState> connections;

    TradeBook trade_book;
    OrderBook order_book;
    UserBook user_book;
    MatchingEngine engine;
    OrderProcessor order_processor;

    void handle_auth_line(ClientState& cs, int fd, const std::string& line);
    void queue_write(int fd, ClientState& cs, const std::string& data);
    void close_connection(int fd);
    bool flush_write_buf(int fd, ClientState& cs);

public:
    Server(int port);
    ~Server();

    void start();
    void stop();
    int create_server_socket();

    void process_request(std::string_view request, std::string& response, uint64_t user_id);

    // Test/embedding helper that registers a user without using
    // the network protocol.
    uint64_t register_user(const std::string& user_name, const std::string& password);
};