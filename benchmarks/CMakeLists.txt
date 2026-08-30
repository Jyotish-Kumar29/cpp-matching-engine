# ==============================================================================
# ENGINE OPERATION BENCHMARKS
# Controlled in-process microbenchmarks for individual engine operations.
# Intended for regression tracking on a consistent machine and build.
# ==============================================================================

add_executable(bench_engine_operations
    bench_engine_operations.cpp
)

target_link_libraries(bench_engine_operations
    matching-engine-core
    benchmark::benchmark
    pthread
)


# ==============================================================================
# THROUGHPUT BENCHMARKS
# In-process order, matching, and mixed-workload throughput benchmarks.
# Results depend on hardware and system conditions.
# ==============================================================================

add_executable(bench_throughput
    bench_throughput.cpp
)

target_link_libraries(bench_throughput
    matching-engine-core
    benchmark::benchmark
    pthread
)


# ==============================================================================
# SYSTEM-DEPENDENT BENCHMARKS
# Concurrency, workload scaling, and system-sensitive measurements.
# Results are affected by scheduling, contention, CPU frequency, and load.
# ==============================================================================

add_executable(bench_system_dependent
    bench_system_dependent.cpp
)

target_link_libraries(bench_system_dependent
    matching-engine-core
    benchmark::benchmark
    pthread
)


# ==============================================================================
# ORDER-PROCESSING LATENCY
# Measures in-process OrderProcessor latency without network or epoll overhead.
# ==============================================================================

add_executable(order_processing_latency
    order_processing_latency.cpp
)

target_link_libraries(order_processing_latency
    matching-engine-core
    pthread
)


# ==============================================================================
# COLD-START SERVER LATENCY
# Client-side whole-server TCP request/response latency measured while the
# server grows from an empty state to each target order-book size.
# Growth and rehash effects are intentionally included.
# ==============================================================================

add_executable(cold_server_latency
    cold_server_latency.cpp
)

target_link_libraries(cold_server_latency
    pthread
)


# ==============================================================================
# STEADY-STATE SERVER LATENCY
# Client-side whole-server TCP request/response latency after pre-seeding
# the server to each target order-book size.
# ==============================================================================

add_executable(steady_server_latency
    steady_server_latency.cpp
)

target_link_libraries(steady_server_latency
    pthread
)
