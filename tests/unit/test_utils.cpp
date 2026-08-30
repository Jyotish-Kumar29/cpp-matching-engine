#include <gtest/gtest.h>

#include <Utils.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

TEST(UtilsTest, NextFieldParsesCorrectly) {
    std::string_view sv = "FIELD1|FIELD2|FIELD3";

    EXPECT_EQ(next_field(sv), "FIELD1");

    EXPECT_EQ(next_field(sv), "FIELD2");

    EXPECT_EQ(next_field(sv), "FIELD3");

    EXPECT_TRUE(sv.empty());
}

TEST(UtilsTest, NextFieldHandlesEmptyFields) {
    std::string_view sv = "||";

    EXPECT_EQ(next_field(sv), "");

    EXPECT_EQ(next_field(sv), "");

    EXPECT_EQ(next_field(sv), "");

    EXPECT_TRUE(sv.empty());
}

TEST(UtilsTest, NextFieldHandlesNoPipes) {
    std::string_view sv = "SINGLE_FIELD";

    EXPECT_EQ(next_field(sv), "SINGLE_FIELD");

    EXPECT_TRUE(sv.empty());
}

TEST(UtilsTest, ParseUint64ValidNumbers) {
    uint64_t result = 0;
    std::string error;

    EXPECT_TRUE(parse_uint64("0", result, error));

    EXPECT_EQ(result, 0);

    EXPECT_TRUE(parse_uint64("12345", result, error));

    EXPECT_EQ(result, 12345);

    EXPECT_TRUE(parse_uint64("18446744073709551615", result, error));

    EXPECT_EQ(result, UINT64_MAX);
}

TEST(UtilsTest, ParseUint64InvalidNumbers) {
    uint64_t result = 0;
    std::string error;

    EXPECT_FALSE(parse_uint64("", result, error));

    EXPECT_EQ(error, "EMPTY_FIELD");

    EXPECT_FALSE(parse_uint64("-1", result, error));

    EXPECT_EQ(error, "NEGATIVE_NOT_ALLOWED");

    EXPECT_FALSE(parse_uint64("+1", result, error));

    EXPECT_EQ(error, "PLUS_SIGN_NOT_ALLOWED");

    EXPECT_FALSE(parse_uint64("abc", result, error));

    EXPECT_EQ(error, "NOT_A_NUMBER");

    EXPECT_FALSE(parse_uint64("18446744073709551616", result, error));

    EXPECT_EQ(error, "NUMBER_TOO_LARGE");

    EXPECT_FALSE(parse_uint64("123abc", result, error));

    EXPECT_EQ(error, "TRAILING_JUNK");
}

TEST(UtilsTest, JoinVectorEmpty) {
    const std::vector<uint64_t> values;

    EXPECT_EQ(join_vector(values), "");
}

TEST(UtilsTest, JoinVectorSingleElement) {
    const std::vector<uint64_t> values = {42};

    EXPECT_EQ(join_vector(values), "42");
}

TEST(UtilsTest, JoinVectorMultipleElements) {
    const std::vector<uint64_t> values = {1, 2, 3, 4};

    EXPECT_EQ(join_vector(values), "1|2|3|4");
}

TEST(UtilsTest, OrderStatusToString) {
    EXPECT_EQ(order_status_to_string(OrderStatus::NEW), "NEW");

    EXPECT_EQ(order_status_to_string(OrderStatus::PARTIAL), "PARTIAL");

    EXPECT_EQ(order_status_to_string(OrderStatus::FILLED), "FILLED");

    EXPECT_EQ(order_status_to_string(OrderStatus::CANCELLED), "CANCELLED");

    EXPECT_EQ(order_status_to_string(OrderStatus::REJECTED), "REJECTED");
}

TEST(UtilsTest, TrimNewline) {
    EXPECT_EQ(trim_newline("hello\n"), "hello");

    EXPECT_EQ(trim_newline("hello\r\n"), "hello");

    EXPECT_EQ(trim_newline("hello"), "hello");

    EXPECT_EQ(trim_newline(""), "");
}