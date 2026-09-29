#include <gtest/gtest.h>

#include <Server.hpp>
#include <cstdint>
#include <string>
#include <vector>

class ServerProtocolTest : public ::testing::Test {
protected:
    Server server{0};
    uint64_t test_user_id = 0;

    void SetUp() override { test_user_id = server.register_user("protocol_test_user", "pass"); }
};

TEST_F(ServerProtocolTest, ProcessNewOrderValid) {
    const std::string request = "NEW|BUY|100|10|1";

    std::string response;

    server.process_request(request, response, test_user_id);

    EXPECT_EQ(response, "ACK|1|1|NEW|0|10\n");
}

TEST_F(ServerProtocolTest, ProcessNewOrderUnknownUser) {
    const std::string request = "NEW|BUY|100|10|1";

    std::string response;

    server.process_request(request, response, 999999);

    EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT", 0) == 0);
}

TEST_F(ServerProtocolTest, ProcessNewOrderMissingFields) {
    const std::vector<std::string> requests = {
        "NEW",
        "NEW|BUY",
        "NEW|BUY|100",
        "NEW|BUY|100|10",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_EQ(response.rfind("REJECT", 0), 0)
            << "request: " << request << " response: " << response;
    }
}

TEST_F(ServerProtocolTest, ProcessNewOrderInvalidSide) {
    const std::string request = "NEW|INVALID|100|10|1";

    std::string response;

    server.process_request(request, response, test_user_id);

    EXPECT_EQ(response, "REJECT|INVALID_INPUT|INVALID_SIDE\n");
}

TEST_F(ServerProtocolTest, ProcessNewOrderInvalidPrice) {
    const std::vector<std::string> requests = {
        "NEW|BUY|abc|10|1",
        "NEW|BUY|-5|10|1",
        "NEW|BUY||10|1",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|PRICE_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessNewOrderInvalidQuantity) {
    const std::vector<std::string> requests = {
        "NEW|BUY|100|abc|1",
        "NEW|BUY|100|-10|1",
        "NEW|BUY|100|0|1",
        "NEW|BUY|100||1",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|QUANTITY_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessNewOrderInvalidClientOrderId) {
    const std::vector<std::string> requests = {
        "NEW|BUY|100|10|abc",
        "NEW|BUY|100|10|-1",
        "NEW|BUY|100|10|",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|CLIENT_ORDER_ID_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessNewOrderNumericOverflow) {
    const std::vector<std::string> requests = {
        "NEW|BUY|18446744073709551616|10|1",
        "NEW|BUY|100|18446744073709551616|1",
        "NEW|BUY|100|10|18446744073709551616",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_EQ(response.rfind("REJECT|INVALID_INPUT", 0), 0)
            << "request: " << request << " response: " << response;
    }
}

TEST_F(ServerProtocolTest, NewOrderThenGetOrder) {
    std::string response;

    server.process_request("NEW|BUY|100|10|42", response, test_user_id);

    ASSERT_EQ(response.rfind("ACK|", 0), 0) << response;

    response.clear();

    server.process_request("GET_ORDER|1", response, test_user_id);

    EXPECT_EQ(response.rfind("ORDER_INFO|", 0), 0) << response;
}

TEST_F(ServerProtocolTest, ProcessWhitespaceIsRejected) {
    const std::vector<std::string> requests = {
        " NEW|BUY|100|10|1",
        "NEW|BUY|100|10|1 ",
        "NEW|BUY| 100|10|1",
        "NEW|BUY|100| 10|1",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT", 0) == 0 || response.rfind("INVALID_COMMAND", 0) == 0)
            << "request: " << request << " response: " << response;
    }
}

TEST_F(ServerProtocolTest, ProcessCancelValid) {
    std::string new_response;

    server.process_request("NEW|BUY|100|10|1", new_response, test_user_id);

    ASSERT_EQ(new_response.rfind("ACK|", 0), 0) << "NEW failed: " << new_response;

    std::string cancel_response;

    server.process_request("CANCEL|1", cancel_response, test_user_id);

    EXPECT_EQ(cancel_response.rfind("CANCEL_ACK|", 0), 0) << "CANCEL failed: " << cancel_response;
}

TEST_F(ServerProtocolTest, ProcessCancelInvalidOrderId) {
    const std::vector<std::string> requests = {
        "CANCEL|abc",
        "CANCEL|-1",
        "CANCEL|",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|ORDER_ID_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessCancelNonexistentOrder) {
    std::string response;

    server.process_request("CANCEL|99999", response, test_user_id);

    EXPECT_EQ(response, "REJECT|CANCEL|NOT_FOUND\n");
}

TEST_F(ServerProtocolTest, ProcessGetMyTradesNoTrades) {
    std::string response;

    server.process_request("GET_MY_TRADES", response, test_user_id);

    EXPECT_EQ(response, "NO_TRADES_HAPPENED\n");
}

TEST_F(ServerProtocolTest, ProcessGetMyOrdersNoOrders) {
    std::string response;

    server.process_request("GET_MY_ORDERS", response, test_user_id);

    EXPECT_EQ(response, "NO_ORDERS\n");
}

TEST_F(ServerProtocolTest, ProcessGetTradeInvalidId) {
    const std::vector<std::string> requests = {
        "GET_TRADE|abc",
        "GET_TRADE|-1",
        "GET_TRADE|",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|TRADE_ID_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessGetTradeNonexistent) {
    std::string response;

    server.process_request("GET_TRADE|99999", response, test_user_id);

    EXPECT_EQ(response, "TRADE|NOT_FOUND\n");
}

TEST_F(ServerProtocolTest, ProcessGetOrderInvalidId) {
    const std::vector<std::string> requests = {
        "GET_ORDER|abc",
        "GET_ORDER|-1",
        "GET_ORDER|",
    };

    for (const auto& request : requests) {
        std::string response;

        server.process_request(request, response, test_user_id);

        EXPECT_TRUE(response.rfind("REJECT|INVALID_INPUT|ORDER_ID_", 0) == 0)
            << "Failed on: " << request;
    }
}

TEST_F(ServerProtocolTest, ProcessGetOrderNonexistent) {
    std::string response;

    server.process_request("GET_ORDER|99999", response, test_user_id);

    EXPECT_EQ(response, "ORDER|NOT_FOUND\n");
}

TEST_F(ServerProtocolTest, ProcessUnknownCommand) {
    std::string response;

    server.process_request("UNKNOWN_COMMAND", response, test_user_id);

    EXPECT_EQ(response, "INVALID_COMMAND.\n");
}

TEST_F(ServerProtocolTest, ProcessEmptyRequest) {
    std::string response;

    server.process_request("", response, test_user_id);

    EXPECT_EQ(response, "INVALID_COMMAND.\n");
}

TEST_F(ServerProtocolTest, ProcessRequestWithExtraFields) {
    // Extra fields are ignored by the current parser; the important property
    // here is that additional fields do not crash the request-processing path.
    std::string response;

    server.process_request("NEW|BUY|100|10|1|EXTRA|FIELD|HERE", response, test_user_id);

    EXPECT_TRUE(response.rfind("ACK", 0) == 0 || response.rfind("REJECT", 0) == 0);
}

TEST_F(ServerProtocolTest, ProcessGetOrderDeniesNonOwnerSameAsNonexistent) {
    const uint64_t other_user = server.register_user("other_user", "pass");

    std::string new_response;

    server.process_request("NEW|BUY|100|10|1", new_response, test_user_id);

    ASSERT_EQ(new_response.rfind("ACK|", 0), 0) << new_response;

    std::string owner_response;

    server.process_request("GET_ORDER|1", owner_response, test_user_id);

    EXPECT_EQ(owner_response.rfind("ORDER_INFO|", 0), 0) << owner_response;

    std::string stranger_response;

    server.process_request("GET_ORDER|1", stranger_response, other_user);

    std::string missing_response;

    server.process_request("GET_ORDER|99999", missing_response, other_user);

    EXPECT_EQ(stranger_response, "ORDER|NOT_FOUND\n");
    EXPECT_EQ(missing_response, "ORDER|NOT_FOUND\n");

    EXPECT_EQ(stranger_response, missing_response);
}

TEST_F(ServerProtocolTest, ProcessGetTradeAllowsBothPartiesDeniesThirdUser) {
    const uint64_t bob = server.register_user("bob_trade_user", "pass");

    const uint64_t carol = server.register_user("carol_trade_user", "pass");

    std::string resp;

    server.process_request("NEW|SELL|100|10|1", resp, test_user_id);

    ASSERT_EQ(resp.rfind("ACK|", 0), 0) << resp;

    server.process_request("NEW|BUY|100|10|1", resp, bob);

    ASSERT_EQ(resp.rfind("ACK|", 0), 0) << resp;

    std::string trades_resp;

    server.process_request("GET_MY_TRADES", trades_resp, test_user_id);

    ASSERT_EQ(trades_resp.rfind("TRADE_LIST|", 0), 0) << trades_resp;

    const uint64_t trade_id = std::stoull(trades_resp.substr(trades_resp.rfind('|') + 1));

    std::string seller_view;
    std::string buyer_view;
    std::string stranger_view;

    server.process_request("GET_TRADE|" + std::to_string(trade_id), seller_view, test_user_id);

    server.process_request("GET_TRADE|" + std::to_string(trade_id), buyer_view, bob);

    server.process_request("GET_TRADE|" + std::to_string(trade_id), stranger_view, carol);

    EXPECT_EQ(seller_view.rfind("TRADE_INFO|", 0), 0) << seller_view;
    EXPECT_EQ(buyer_view.rfind("TRADE_INFO|", 0), 0) << buyer_view;
    EXPECT_EQ(stranger_view, "TRADE|NOT_FOUND\n");
}

TEST_F(ServerProtocolTest, ProcessCancelUnauthorizedMatchesNotFoundExactly) {
    const uint64_t other_user = server.register_user("cancel_other_user", "pass");

    std::string new_response;

    server.process_request("NEW|BUY|100|10|1", new_response, test_user_id);

    ASSERT_EQ(new_response.rfind("ACK|", 0), 0) << new_response;

    std::string stranger_cancel;

    server.process_request("CANCEL|1", stranger_cancel, other_user);

    std::string missing_cancel;

    server.process_request("CANCEL|99999", missing_cancel, other_user);

    EXPECT_EQ(stranger_cancel, "REJECT|CANCEL|NOT_FOUND\n");
    EXPECT_EQ(missing_cancel, "REJECT|CANCEL|NOT_FOUND\n");
    EXPECT_EQ(stranger_cancel, missing_cancel);

    // Confirm the order genuinely wasn't cancelled by the stranger's attempt.
    std::string owner_view;

    server.process_request("GET_ORDER|1", owner_view, test_user_id);

    EXPECT_NE(owner_view.find("|NEW|"), std::string::npos) << owner_view;
}