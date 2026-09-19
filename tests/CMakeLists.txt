# ==============================================================================
# Unit tests
# ==============================================================================

add_executable(test_order_book unit/test_order_book.cpp)
target_link_libraries(test_order_book PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_order_book)

add_executable(test_trade_book unit/test_trade_book.cpp)
target_link_libraries(test_trade_book PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_trade_book)

add_executable(test_user_book unit/test_user_book.cpp)
target_link_libraries(test_user_book PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_user_book)

add_executable(test_utils unit/test_utils.cpp)
target_link_libraries(test_utils PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_utils)

add_executable(test_matching_engine unit/test_matching_engine.cpp)
target_link_libraries(test_matching_engine PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_matching_engine)

add_executable(test_order_processor unit/test_order_processor.cpp)
target_link_libraries(test_order_processor PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_order_processor)

add_executable(test_server_protocol unit/test_server_protocol.cpp)
target_link_libraries(test_server_protocol PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_server_protocol)


# ==============================================================================
# Integration tests
# ==============================================================================

add_executable(test_full_flow integration/test_full_flow.cpp)
target_link_libraries(test_full_flow PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_full_flow)

add_executable(test_server_client integration/test_server_client.cpp)
target_link_libraries(test_server_client PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(test_server_client)


# # ==============================================================================
# # Stress tests
# # ==============================================================================

# add_executable(concurrency_stress stress/concurrency_stress.cpp)
# target_link_libraries(concurrency_stress PRIVATE matching-engine-core pthread)

# add_executable(user_stress stress/user_stress.cpp)
# target_link_libraries(user_stress PRIVATE matching-engine-core pthread)


# ==============================================================================
# Chaos tests
# ==============================================================================

add_executable(disconnect_test chaos/disconnect_test.cpp)
target_link_libraries(disconnect_test PRIVATE matching-engine-core gtest_main pthread)
gtest_discover_tests(disconnect_test)


# ==============================================================================
# Scalability tests
# ==============================================================================

add_executable(scalability_test stress/scalability_test.cpp)
target_link_libraries(scalability_test PRIVATE matching-engine-core pthread)