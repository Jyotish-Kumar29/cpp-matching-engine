#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <Server.hpp>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

class ServerClientTest : public ::testing::Test {
protected:
    Server* server = nullptr;
    std::thread server_thread;
    int port = 18080;
    int sock = -1;

    void SetUp() override {
        server = new Server(port);

        server_thread = std::thread([this]() { server->start(); });

        // Allow the server thread to initialize before connecting.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));

        sock = connect_to_server();

        ASSERT_GE(sock, 0) << "Failed to connect to server";

        const std::string register_command = "REGISTER|testuser|testpass\n";

        ASSERT_EQ(send(sock, register_command.c_str(), register_command.size(), 0),
                  static_cast<ssize_t>(register_command.size()));

        char buffer[1024];

        const ssize_t bytes = recv(sock, buffer, sizeof(buffer) - 1, 0);

        ASSERT_GT(bytes, 0) << "Failed to receive registration response";

        buffer[bytes] = '\0';

        const std::string response(buffer);

        ASSERT_TRUE(response.rfind("REGISTER_OK|", 0) == 0) << "Registration failed: " << response;
    }

    void TearDown() override {
        if (sock >= 0) {
            close(sock);
            sock = -1;
        }

        if (server != nullptr) {
            server->stop();

            if (server_thread.joinable()) {
                server_thread.join();
            }

            delete server;
            server = nullptr;
        }
    }

    int connect_to_server() {
        int socket_fd = socket(AF_INET, SOCK_STREAM, 0);

        if (socket_fd < 0) {
            return -1;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);

        if (inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) != 1) {
            close(socket_fd);
            return -1;
        }

        if (connect(socket_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            close(socket_fd);
            return -1;
        }

        return socket_fd;
    }

    std::string send_command(const std::string& command) {
        if (send(sock, command.c_str(), command.size(), 0) !=
            static_cast<ssize_t>(command.size())) {
            return "";
        }

        char buffer[4096];

        const ssize_t bytes = recv(sock, buffer, sizeof(buffer) - 1, 0);

        if (bytes <= 0) {
            return "";
        }

        buffer[bytes] = '\0';

        return std::string(buffer);
    }
};

TEST_F(ServerClientTest, PlaceOrder) {
    const std::string response = send_command("NEW|BUY|100|10|1\n");

    EXPECT_TRUE(response.rfind("ACK|", 0) == 0) << "Got: " << response;
}

TEST_F(ServerClientTest, InvalidCommand) {
    const std::string response = send_command("INVALID_COMMAND\n");

    EXPECT_EQ(response, "INVALID_COMMAND.\n");
}

TEST_F(ServerClientTest, MultipleRequests) {
    const std::string batch =
        "NEW|BUY|100|10|1\n"
        "NEW|SELL|100|10|2\n"
        "GET_MY_ORDERS\n";

    ASSERT_EQ(send(sock, batch.c_str(), batch.size(), 0), static_cast<ssize_t>(batch.size()));

    std::string all_responses;
    char buffer[4096];

    timeval tv{};
    tv.tv_sec = 2;
    tv.tv_usec = 0;

    ASSERT_EQ(setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    ssize_t bytes;

    while ((bytes = recv(sock, buffer, sizeof(buffer) - 1, 0)) > 0) {
        buffer[bytes] = '\0';
        all_responses += buffer;

        if (all_responses.find("ORDER_LIST") != std::string::npos) {
            break;
        }
    }

    EXPECT_NE(all_responses.find("ACK|1|"), std::string::npos);

    EXPECT_NE(all_responses.find("ACK|2|"), std::string::npos);

    EXPECT_NE(all_responses.find("ORDER_LIST"), std::string::npos);
}

TEST_F(ServerClientTest, LargeResponseFullyDelivered) {
    // Exercise the server write buffer and EPOLLOUT path with a response
    // large enough that a single send() is insufficient.
    constexpr int kNumOrders = 20000;

    timeval tv{};
    tv.tv_sec = 5;
    tv.tv_usec = 0;

    ASSERT_EQ(setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    for (int i = 0; i < kNumOrders; ++i) {
        const std::string command =
            "NEW|BUY|" + std::to_string(90 + (i % 5)) + "|1|" + std::to_string(i) + "\n";

        ASSERT_EQ(send(sock, command.c_str(), command.size(), 0),
                  static_cast<ssize_t>(command.size()));

        // Consume the ACK before issuing the next request so the test does
        // not build up a large request pipeline of its own.
        char ack_buffer[256];

        const ssize_t bytes = recv(sock, ack_buffer, sizeof(ack_buffer), 0);

        ASSERT_GT(bytes, 0) << "Failed to receive ACK for order " << i;
    }

    ASSERT_EQ(send(sock, "GET_MY_ORDERS\n", 14, 0), 14);

    std::string response;
    char buffer[65536];

    ssize_t bytes;

    // Read until the newline terminator. A truncated response will normally
    // result in the timeout firing before the complete message arrives.
    while (response.empty() || response.back() != '\n') {
        bytes = recv(sock, buffer, sizeof(buffer), 0);

        ASSERT_GT(bytes, 0) << "Connection stalled or closed before "
                               "the full response arrived; got "
                            << response.size() << " bytes";

        response.append(buffer, static_cast<size_t>(bytes));
    }

    ASSERT_TRUE(response.rfind("ORDER_LIST|", 0) == 0) << "Got: " << response.substr(0, 100);

    const size_t first_pipe = response.find('|');

    const size_t second_pipe = response.find('|', first_pipe + 1);

    ASSERT_NE(second_pipe, std::string::npos);

    const int reported_count =
        std::stoi(response.substr(first_pipe + 1, second_pipe - first_pipe - 1));

    EXPECT_EQ(reported_count, kNumOrders);

    const std::string ids_section = response.substr(second_pipe + 1);

    const int pipe_count =
        static_cast<int>(std::count(ids_section.begin(), ids_section.end(), '|'));

    // N IDs joined by '|' contain N - 1 separators.
    EXPECT_EQ(pipe_count, kNumOrders - 1)
        << "Order ID list looks truncated; response was " << response.size() << " bytes";
}

TEST_F(ServerClientTest, FailedLoginDeliversBothLinesBeforeClosing) {
    int fresh_fd = connect_to_server();

    ASSERT_GE(fresh_fd, 0);

    const std::string login_command = "LOGIN|1|definitely-wrong-password\n";

    ASSERT_EQ(send(fresh_fd, login_command.c_str(), login_command.size(), 0),
              static_cast<ssize_t>(login_command.size()));

    timeval tv{};
    tv.tv_sec = 2;
    tv.tv_usec = 0;

    ASSERT_EQ(setsockopt(fresh_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    std::string response;
    char buffer[256];
    ssize_t bytes;

    while (std::count(response.begin(), response.end(), '\n') < 2) {
        bytes = recv(fresh_fd, buffer, sizeof(buffer) - 1, 0);

        ASSERT_GT(bytes, 0) << "connection closed before both rejection lines arrived; got: "
                            << response;

        response.append(buffer, static_cast<size_t>(bytes));
    }

    EXPECT_EQ(response, "AUTH_REJECT|INVALID_CREDENTIALS\nCLOSING_CONNECTION...\n");

    // Server should close the connection shortly after both lines are sent.
    char probe;

    bytes = recv(fresh_fd, &probe, 1, 0);

    EXPECT_EQ(bytes, 0) << "expected orderly close after the rejection was delivered";

    close(fresh_fd);
}

TEST_F(ServerClientTest, OversizedRequestDeliversWarningBeforeClosing) {
    int fresh_fd = connect_to_server();

    ASSERT_GE(fresh_fd, 0);

    // No newline, so it accumulates in read_buf until the MAX_REQUEST_SIZE
    // guard fires mid-stream. No auth needed first — the size guard applies
    // before the AUTH/READY state check.
    const std::string garbage(70 * 1024, 'x');

    ASSERT_EQ(send(fresh_fd, garbage.data(), garbage.size(), 0),
              static_cast<ssize_t>(garbage.size()));

    timeval tv{};
    tv.tv_sec = 2;
    tv.tv_usec = 0;

    ASSERT_EQ(setsockopt(fresh_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

    std::string response;
    char buffer[256];
    ssize_t bytes;

    while (response.empty() || response.back() != '\n') {
        bytes = recv(fresh_fd, buffer, sizeof(buffer) - 1, 0);

        ASSERT_GT(bytes, 0) << "connection closed before the warning arrived; got: " << response;

        response.append(buffer, static_cast<size_t>(bytes));
    }

    EXPECT_EQ(response, "REQUEST IS TOO LONG\n");

    char probe;
    bytes = recv(fresh_fd, &probe, 1, 0);

    if (bytes < 0) {
        EXPECT_TRUE(errno == ECONNRESET || errno == ECONNABORTED)
            << "unexpected recv() error: " << strerror(errno);
    } else {
        EXPECT_EQ(bytes, 0);
    }

    close(fresh_fd);
}