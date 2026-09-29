#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <Server.hpp>
#include <Types.hpp>
#include <Utils.hpp>
#include <charconv>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

constexpr int MAX_EVENTS = 1024;
constexpr int BUFFER_SIZE = 1024;
constexpr size_t MAX_REQUEST_SIZE = 64 * 1024;

int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags == -1) {
        return -1;
    }

    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

uint64_t Server::register_user(const std::string& user_name, const std::string& password) {
    return user_book.register_user(user_name, password);
}

int Server::create_server_socket() {
    int server_fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);

    if (server_fd < 0) {
        perror("socket");
        return -1;
    }

    int opt = 1;

    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt");
        close(server_fd);
        return -1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (bind(server_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind");
        close(server_fd);
        return -1;
    }

    if (listen(server_fd, SOMAXCONN) < 0) {
        perror("listen");
        close(server_fd);
        return -1;
    }

    return server_fd;
}

Server::Server(int port_)
    : server_fd(-1),
      port(port_),
      epoll_fd(-1),
      wakeup_fd(-1),
      order_processor(engine, order_book, trade_book, user_book) {
    wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    if (wakeup_fd == -1) {
        throw std::runtime_error(std::string("eventfd failed: ") + strerror(errno));
    }
}

Server::~Server() {
    for (auto& [fd, cs] : connections) {
        close(fd);
    }

    connections.clear();

    if (wakeup_fd >= 0) {
        close(wakeup_fd);
        wakeup_fd = -1;
    }

    if (epoll_fd >= 0) {
        close(epoll_fd);
        epoll_fd = -1;
    }

    if (server_fd >= 0) {
        close(server_fd);
        server_fd = -1;
    }
}

void Server::close_connection(int fd) {
    auto it = connections.find(fd);

    if (it == connections.end()) {
        return;
    }

    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, nullptr);

    close(fd);
    connections.erase(it);
}

bool Server::flush_write_buf(int fd, ClientState& cs) {
    while (!cs.write_buf.empty()) {
        ssize_t sent = send(fd, cs.write_buf.data(), cs.write_buf.size(), MSG_NOSIGNAL);

        if (sent == 0) {
            close_connection(fd);
            return false;
        }

        if (sent > 0) {
            cs.write_buf.erase(0, static_cast<size_t>(sent));
            continue;
        }

        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }

        if (errno == EINTR) {
            continue;
        }

        close_connection(fd);
        return false;
    }

    return true;
}

void Server::queue_write(int fd, ClientState& cs, const std::string& data) {
    cs.write_buf.append(data);

    if (!flush_write_buf(fd, cs)) {
        return;
    }

    if (cs.write_buf.empty()) {
        if (cs.pending_close) {
            close_connection(fd);
        }
        return;
    }

    epoll_event ev{};
    ev.data.fd = fd;

    // Keep EPOLLOUT disabled while the output buffer is empty. Once a
    // partial write occurs, EPOLLOUT is enabled so epoll wakes us when
    // the socket becomes writable again.
    ev.events = EPOLLIN | EPOLLET | EPOLLHUP | EPOLLRDHUP;

    if (!cs.write_buf.empty()) {
        ev.events |= EPOLLOUT;
    }

    epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev);
}

void Server::handle_auth_line(ClientState& cs, int fd, const std::string& line) {
    std::string_view sv(line);
    std::string_view command = next_field(sv);

    if (command == "REGISTER") {
        std::string_view user_name = next_field(sv);

        std::string_view password = sv;

        if (user_name.empty() || password.empty()) {
            queue_write(fd, cs, "AUTH_REJECT|EMPTY_CREDENTIALS\n");
            return;
        }

        uint64_t user_id = user_book.register_user(std::string(user_name), std::string(password));

        cs.user_id = user_id;
        cs.state = ConnState::READY;

        queue_write(fd, cs, "REGISTER_OK|" + std::to_string(user_id) + "\n");

    } else if (command == "LOGIN") {
        std::string_view user_id_str = next_field(sv);

        std::string_view password = sv;

        uint64_t user_id = 0;
        std::string err;

        bool ok = parse_uint64(user_id_str, user_id, err) && user_book.exists(user_id) &&
                  user_book.authenticate_user(user_id, std::string(password));

        if (!ok) {
            cs.pending_close = true;
            queue_write(fd, cs, "AUTH_REJECT|INVALID_CREDENTIALS\nCLOSING_CONNECTION...\n");
            return;
        }

        cs.user_id = user_id;
        cs.state = ConnState::READY;

        queue_write(fd, cs,
                    "AUTH_OK|" + std::to_string(user_id) + "\n" + "Hi " +
                        user_book.get_user_name(user_id) + "\n");

    } else {
        queue_write(fd, cs, "AUTH_REJECT|UNKNOWN_COMMAND\n");
    }
}

void Server::start() {
    server_fd = create_server_socket();

    if (server_fd < 0) {
        std::cerr << "Failed to create server socket, aborting.\n";
        return;
    }

    epoll_fd = epoll_create1(0);

    if (epoll_fd < 0) {
        perror("epoll_create1");
        close(server_fd);
        return;
    }

    epoll_event wakeup_ev{};
    wakeup_ev.events = EPOLLIN;
    wakeup_ev.data.fd = wakeup_fd;

    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, wakeup_fd, &wakeup_ev);

    epoll_event server_ev{};
    server_ev.events = EPOLLIN | EPOLLET;
    server_ev.data.fd = server_fd;

    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, server_fd, &server_ev) < 0) {
        perror("epoll_ctl: server_fd");
        close(server_fd);
        close(epoll_fd);
        return;
    }

    epoll_event events[MAX_EVENTS];
    char buffer[BUFFER_SIZE];

    std::cout << "Epoll server is listening on port " << port << "\n";

    while (!should_stop.load()) {
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, -1);

        if (nfds < 0) {
            perror("epoll_wait");
            break;
        }

        for (int i = 0; i < nfds; ++i) {
            int fd = events[i].data.fd;

            if (fd == wakeup_fd) {
                uint64_t val;
                read(wakeup_fd, &val, sizeof(val));
                continue;
            }

            if (fd == server_fd) {
                // EPOLLET requires draining accept() until EAGAIN.
                while (true) {
                    sockaddr_in client_addr{};
                    socklen_t addr_len = sizeof(client_addr);

                    int client_fd =
                        accept(server_fd, reinterpret_cast<sockaddr*>(&client_addr), &addr_len);

                    if (client_fd < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }

                        perror("accept");
                        break;
                    }

                    set_nonblocking(client_fd);

                    connections.emplace(client_fd, ClientState{});

                    epoll_event client_ev{};
                    client_ev.events = EPOLLIN | EPOLLET | EPOLLHUP | EPOLLRDHUP;
                    client_ev.data.fd = client_fd;

                    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, client_fd, &client_ev) < 0) {
                        perror("epoll_ctl: client");
                        close(client_fd);
                    }
                }

                continue;
            }

            if (events[i].events & EPOLLOUT) {
                auto it = connections.find(fd);

                if (it != connections.end()) {
                    if (!flush_write_buf(fd, it->second)) {
                        continue;
                    }

                    if (it->second.write_buf.empty()) {
                        if (it->second.pending_close) {
                            close_connection(fd);
                            continue;
                        }

                        epoll_event ev{};
                        ev.events = EPOLLIN | EPOLLET | EPOLLHUP | EPOLLRDHUP;
                        ev.data.fd = fd;

                        epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &ev);
                    }
                }
            }

            if (events[i].events & EPOLLIN) {
                auto it = connections.find(fd);

                if (it == connections.end()) {
                    continue;
                }

                ClientState& cs = it->second;

                if (cs.pending_close) {
                    // Already scheduled to close (e.g. failed login, oversized request).
                    // Don't process any further buffered input from this connection.
                    continue;
                }

                bool dead = false;
                bool eof = false;

                // EPOLLET requires reading until EAGAIN.
                while (true) {
                    ssize_t bytes_read = read(fd, buffer, BUFFER_SIZE - 1);

                    if (bytes_read < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }

                        close_connection(fd);
                        dead = true;
                        break;
                    }

                    if (bytes_read == 0) {
                        // A FIN does not discard bytes already buffered.
                        // Process complete requests first, then close.
                        eof = true;
                        break;
                    }

                    cs.read_buf.append(buffer, static_cast<size_t>(bytes_read));

                    if (cs.read_buf.size() > MAX_REQUEST_SIZE) {
                        cs.pending_close = true;
                        queue_write(fd, cs, "REQUEST IS TOO LONG\n");
                        dead = true;
                        break;
                    }
                }

                if (dead) {
                    continue;
                }

                // One read may contain multiple requests or only part of
                // a request, so framing is handled from the persistent buffer.
                size_t pos;

                while ((pos = cs.read_buf.find('\n')) != std::string::npos) {
                    if (cs.pending_close) {
                        break;
                    }

                    std::string line = cs.read_buf.substr(0, pos);

                    cs.read_buf.erase(0, pos + 1);

                    if (cs.state != ConnState::READY) {
                        handle_auth_line(cs, fd, line);
                    } else {
                        std::string response;

                        process_request(line, response, cs.user_id);

                        queue_write(fd, cs, response);
                    }

                    if (connections.find(fd) == connections.end()) {
                        break;
                    }
                }

                // If the peer half-closed after sending a complete request,
                // process the buffered request(s) before closing the socket.
                if (eof && connections.find(fd) != connections.end()) {
                    close_connection(fd);
                    continue;
                }
            }

            // Handle hangups that arrived without EPOLLIN. This can happen
            // when the peer connects and immediately closes without sending data.
            if ((events[i].events & (EPOLLRDHUP | EPOLLHUP)) && !(events[i].events & EPOLLIN) &&
                connections.find(fd) != connections.end()) {
                close_connection(fd);
            }
        }
    }
}

void Server::stop() {
    should_stop.store(true);

    if (wakeup_fd >= 0) {
        uint64_t one = 1;

        write(wakeup_fd, &one, sizeof(one));
    }
}

void Server::process_request(std::string_view request, std::string& response, uint64_t user_id) {
    std::string_view command = next_field(request);

    if (command == "NEW") {
        std::string_view side_str = next_field(request);

        Side side;

        if (side_str == "BUY") {
            side = Side::BUY;
        } else if (side_str == "SELL") {
            side = Side::SELL;
        } else {
            response = "REJECT|INVALID_INPUT|INVALID_SIDE\n";
            return;
        }

        std::string err;

        std::string_view price_str = next_field(request);

        uint64_t price = 0;

        if (!parse_uint64(price_str, price, err)) {
            response = "REJECT|INVALID_INPUT|PRICE_" + err + "\n";
            return;
        }

        std::string_view qty_str = next_field(request);

        uint64_t qty = 0;

        if (!parse_uint64(qty_str, qty, err)) {
            response = "REJECT|INVALID_INPUT|QUANTITY_" + err + "\n";
            return;
        }

        if (qty == 0) {
            response =
                "REJECT|INVALID_INPUT|"
                "QUANTITY_ZERO_NOT_ALLOWED\n";
            return;
        }

        std::string_view client_order_id_str = next_field(request);

        uint64_t client_order_id = 0;

        if (!parse_uint64(client_order_id_str, client_order_id, err)) {
            response =
                "REJECT|INVALID_INPUT|"
                "CLIENT_ORDER_ID_" +
                err + "\n";
            return;
        }

        ProcessResult result =
            order_processor.handle_new_order(user_id, side, price, qty, client_order_id);

        if (result.outcome == RequestOutcome::SUCCESS) {
            response = "ACK|" + std::string(client_order_id_str) + "|" +
                       std::to_string(result.order_id) + "|" +
                       order_status_to_string(result.status) + "|" +
                       std::to_string(result.qty_filled) + "|" +
                       std::to_string(result.qty_remaining) + "\n";

        } else if (result.outcome == RequestOutcome::INVALID_INPUT) {
            response = "REJECT|INVALID_INPUT|UNKNOWN\n";

        } else {
            response =
                "REJECT|UNKNOWN|"
                "MALFORMED_REQUEST\n";
        }

    } else if (command == "CANCEL") {
        std::string_view order_id_str = next_field(request);

        uint64_t order_id = 0;
        std::string err;

        if (!parse_uint64(order_id_str, order_id, err)) {
            response = "REJECT|INVALID_INPUT|ORDER_ID_" + err + "\n";
            return;
        }

        ProcessResult result = order_processor.handle_cancel(user_id, order_id);

        if (result.outcome == RequestOutcome::ALREADY_TERMINAL) {
            response = "REJECT|CANCEL|ALREADY_TERMINAL\n";

        } else if (result.outcome == RequestOutcome::NOT_FOUND) {
            response = "REJECT|CANCEL|NOT_FOUND\n";

        } else if (result.outcome == RequestOutcome::UNAUTHORIZED) {
            response = "REJECT|CANCEL|NOT_FOUND\n";

        } else if (result.outcome == RequestOutcome::SUCCESS) {
            response = "CANCEL_ACK|" + std::to_string(order_id) + "\n";

        } else {
            response = "REJECT|UNKNOWN|MALFORMED_REQUEST\n";
        }

    } else if (command == "GET_MY_TRADES") {
        std::vector<uint64_t> trades = order_processor.get_user_trades(user_id);

        if (trades.empty()) {
            response = "NO_TRADES_HAPPENED\n";
            return;
        }

        response = "TRADE_LIST|" + std::to_string(trades.size()) + "|";

        response.append(join_vector(trades));

        response.push_back('\n');

    } else if (command == "GET_TRADE") {
        std::string_view trade_id_str = next_field(request);

        uint64_t trade_id = 0;
        std::string err;

        if (!parse_uint64(trade_id_str, trade_id, err)) {
            response = "REJECT|INVALID_INPUT|TRADE_ID_" + err + "\n";
            return;
        }

        Trade trade;

        if (order_processor.get_trade(trade_id, trade)) {
            const uint64_t buyer = order_book.get_user_id(trade.buy_order_id);
            const uint64_t seller = order_book.get_user_id(trade.sell_order_id);

            if (user_id != buyer && user_id != seller) {
                response = "TRADE|NOT_FOUND\n";
                return;
            }

            response = "TRADE_INFO|" + std::to_string(trade.trade_id) + "|" +
                       std::to_string(trade.buy_order_id) + "|" +
                       std::to_string(trade.sell_order_id) + "|" + std::to_string(trade.price) +
                       "|" + std::to_string(trade.quantity) + "|" +
                       timestamp_to_string(trade.timestamp) + "\n";

        } else {
            response = "TRADE|NOT_FOUND\n";
        }

    } else if (command == "GET_MY_ORDERS") {
        std::vector<uint64_t> orders = order_processor.get_user_orders(user_id);

        if (orders.empty()) {
            response = "NO_ORDERS\n";
            return;
        }

        response = "ORDER_LIST|" + std::to_string(orders.size()) + "|";

        response.append(join_vector(orders));

        response.push_back('\n');

    } else if (command == "GET_ORDER") {
        std::string_view order_id_str = next_field(request);

        uint64_t order_id = 0;
        std::string err;

        if (!parse_uint64(order_id_str, order_id, err)) {
            response = "REJECT|INVALID_INPUT|ORDER_ID_" + err + "\n";
            return;
        }

        Order order;

        if (order_processor.get_order(order_id, order)) {
            if (order.user_id != user_id) {
                response = "ORDER|NOT_FOUND\n";
                return;
            }

            response = "ORDER_INFO|" + std::to_string(order.order_id) + "|" +
                       std::to_string(order.price) + "|" + std::to_string(order.qty_original) +
                       "|" + std::to_string(order.qty_remaining) + "|" +
                       order_status_to_string(order.status) + "|" +
                       timestamp_to_string(order.timestamp) + "\n";

        } else {
            response = "ORDER|NOT_FOUND\n";
        }

    } else {
        response = "INVALID_COMMAND.\n";
    }
}