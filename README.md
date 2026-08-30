# cpp-matching-engine

![Tests](https://github.com/Jyotish-Kumar29/cpp-matching-engine/actions/workflows/tests.yml/badge.svg)

A single-instrument order-matching engine written in C++17, exposed over a
custom TCP text protocol via a hand-rolled epoll event loop. Built as a
learning/portfolio project to understand order book data structures,
concurrency, and network servers from first principles (no external
networking or matching libraries).

## What it is

- A price-time priority limit order book (single instrument) with matching,
  partial fills, and cancellation.
- A TCP server that speaks a small pipe-delimited text protocol
  (`REGISTER`, `LOGIN`, `NEW`, `CANCEL`, `GET_ORDER`, `GET_TRADE`,
  `GET_MY_ORDERS`, `GET_MY_TRADES`).
- A non-blocking, edge-triggered `epoll` event loop — one thread handles all
  connections; there is no thread-per-connection and no async framework.
- In-memory only. Nothing is persisted; a restart loses all state.

## Architecture

```
Server (epoll event loop, single thread)
  -> per-connection ClientState (read/write buffers, auth state)
  -> OrderProcessor (shared_mutex: unique lock for writes, shared lock for reads)
       -> MatchingEngine   (bids/asks as std::map<price, std::list<order_id>>,
                             unordered_map<order_id, iterator> for O(1) cancel)
       -> OrderBook        (unordered_map<order_id, Order>)
       -> TradeBook        (unordered_map<trade_id, Trade>)
       -> UserBook         (unordered_map<user_id, UserInfo>, own shared_mutex)
```

- Price levels are ordered maps (`std::map`) so best-price lookup is O(log
  levels); within a level, orders are a `std::list` in arrival order, giving
  correct price-time priority.
- Cancellation is O(1) average via a `order_id -> list iterator` index,
  rather than scanning price levels.
- The matching path skips self-trades (an incoming order does not match
  against a resting order from the same user): the resting order is passed
  over in place — the price-level list is walked with an iterator rather
  than always popping the front — so it stays on the book and remains
  eligible to match against a different user's order later. If no other
  liquidity is available, both the incoming and resting orders end up
  unfilled rather than trading against each other.
- `OrderProcessor` serializes all matching-engine mutations behind a single
  `shared_mutex`. Reads (`GET_ORDER`, `GET_TRADE`, `GET_MY_ORDERS`,
  `GET_MY_TRADES`) take a shared lock and can run concurrently with each
  other; writes (`NEW`, `CANCEL`) take a unique lock and serialize with
  everything else. This is the main concurrency bottleneck under
  write-heavy load — see "Known limitations." (`GET_MY_ORDERS`/
  `GET_MY_TRADES` originally read directly from `UserBook`'s own mutex,
  bypassing `engine_mutex` entirely — a trade recorded under one lock
  wasn't guaranteed visible to a concurrent read guarded by the other. Both
  now go through `OrderProcessor`, under the same lock as the writes that
  produce the data they return.)
- The network layer is one `epoll` instance, edge-triggered, non-blocking
  sockets, with manual buffering for partial reads/writes and backpressure
  (`EPOLLOUT` toggled on/off based on whether the write buffer has data).

## Protocol (example)

```
> REGISTER|alice|password123
< REGISTER_OK|1
> NEW|BUY|100|10|1
< ACK|1|1|NEW|0|10
> GET_ORDER|1
< ORDER_INFO|1|100|10|10|NEW|2026-08-29 10:00:00
> CANCEL|1
< CANCEL_ACK|1
```

Fields for `ACK`: `client_order_id | order_id | status | qty_filled | qty_remaining`.

Full command reference — every request/response format, all rejection
reasons, and a worked example session — is in
[`docs/PROTOCOLS.md`](docs/PROTOCOLS.md).

## Build & run

```bash
./scripts/build/build_all.sh       # server + tests/benchmarks (release) + ASan + TSan builds
./scripts/run/run_all.sh           # runs the full test/benchmark suite described below
./scripts/run/manage_server.sh start [port]   # default port 8080
```

Individual pieces (`build_server.sh`, `build_tests_benchmarks.sh`,
`build_asan.sh`, `build_tsan.sh`, `run_tests.sh`, `run_benchmarks.sh`) can be
run separately; see `scripts/`.

### System limits for load testing

The stress and scalability tests open a large number of concurrent
connections/sockets, so two OS limits matter:

```bash
ulimit -n 200000
sudo sysctl -w net.ipv4.ip_local_port_range="1024 65535"
```

- `ulimit -n 200000` raises the per-process open-file-descriptor limit
  (each socket counts as one fd; the default limit on most systems, ~1024,
  is nowhere near enough for the 64k-connection scalability test).
  `run_tests.sh` already sets this itself for its own scalability-test
  section, so you don't need to set it manually just to run the standard
  suite.
- `sudo sysctl -w net.ipv4.ip_local_port_range="1024 65535"` widens the
  range of local (ephemeral) ports the kernel is willing to hand out for
  outgoing connections. This is **not** set by any script — when the load
  generator opens tens of thousands of client connections to the same
  server address, it will run out of ephemeral ports under the (smaller)
  default range and start failing to connect. Set this manually before
  running the scalability test directly, or before running
  `run_all.sh`/`run_tests.sh` end to end.

## Manual testing

To try the server by hand without the test harness:

```bash
./scripts/build/build_server.sh
./scripts/run/manage_server.sh start        # starts on port 8080
nc 127.0.0.1 8080
```

Then, in the `nc` session:

```
REGISTER|alice|pass123
REGISTER_OK|1

NEW|BUY|100|10|1
ACK|1|1|NEW|0|10

NEW|SELL|100|4|2
ACK|2|2|FILLED|4|0

GET_ORDER|1
ORDER_INFO|1|100|10|6|PARTIAL|2026-08-29 10:00:00

GET_MY_TRADES
TRADE_LIST|1|1

CANCEL|1
CANCEL_ACK|1
```

Open a second `nc` session and `REGISTER` a second user to see matching
across two connections (a resting order placed by one connection can be
filled by a `NEW` sent from the other). `LOGIN|<user_id>|<password>` lets a
disconnected client resume as the same user in a later session.

Stop the server with `./scripts/run/manage_server.sh stop` when done.

## Continuous integration

`.github/workflows/tests.yml` runs on every push/PR, entirely inside a
`fedora:latest` container (GitHub does not host a native Fedora runner, so
every job runs a Fedora container on top of the standard `ubuntu-latest`
VM — the build toolchain, `dnf`, and everything the tests touch is Fedora's,
not the host's):

- the 105 unit/integration tests, in release, ASan+UBSan, and TSan builds
  (three separate jobs, so a sanitizer failure is visible on its own)
- the concurrency and UserBook stress tests
- the TCP chaos and malformed-protocol test scripts, against a live server
  started in CI
- a scaled-down version of the connection-scalability test (10,000 clients /
  45s, rather than the 64,508 clients / 120s used for the number quoted
  below) — a real order of magnitude, enough to meaningfully exercise the
  same accept/read/write path, without the resource and flakiness risk of
  the full connection count on a shared runner

The full 64,508-client scalability run and the whole-server latency sweeps
(up to a 10,000,000-order book) are not run on every push: the latency
numbers below depend on stable, unshared hardware — a noisy CI runner would
produce numbers that don't mean anything — and the full scalability run
takes several minutes. The full scalability test can still be triggered
on demand via `workflow_dispatch` (`run_full_scalability: true`), which
reproduces the exact numbers quoted below; the benchmark numbers were
measured locally, as described in Performance.

## Testing

The test suite is deliberately extensive because correctness bugs in a
matching engine, such as crossed trades, lost fills, or priority inversions,
can be difficult to detect through inspection alone.

Raw output of a complete local run (`./scripts/run/run_all.sh` — release,
ASan+UBSan, and TSan, plus stress/chaos/scalability) is committed at
[`docs/tests_logs/all_tests_results_20260830_190625.log`](docs/tests_logs/all_tests_results_20260830_190625.log),
unedited, for anyone who wants the exact numbers rather than the summary
below.

- **105 unit/integration tests** (GoogleTest) covering the order book,
  trade book, user book, matching logic (price-time priority, partial
  fills, multi-level sweeps, cancel/authorize paths, self-trade handling), the protocol parser,
  and full request/response flows over a real socket.
- The same 105 tests are also run under **AddressSanitizer + UndefinedBehaviorSanitizer** and **ThreadSanitizer** to check for memory errors, undefined behavior, and data races — all pass in both configurations.
- **Self-trade coverage**: matching tests now explicitly cover skipping a same-user resting order, preserving later liquidity, and avoiding an unbounded same-user queue.
- **Concurrency stress test**: 6 concurrent trading threads + 4 read-only
  threads for 5s, checking invariants (`qty_remaining <= qty_original`,
  every trade's referenced orders are retrievable, etc.) rather than fixed
  outcomes, since the load is non-deterministic. 0 invariant failures across
  runs.
- **UserBook stress test**: 8 threads x 10,000 registrations concurrently
  with 4 read-only query threads — 0 registration/auth/read failures.
- **Chaos tests** against the real socket layer: byte-by-byte "drip feed"
  delivery, requests split across writes (including split across the
  server's 1024-byte read buffer), pipelined requests in one `send()`,
  half-close behavior, and an oversized/unterminated request. 14/14 pass.
- **Malformed-protocol fuzzing**: random bytes, random printable strings,
  null bytes, oversized fields (10,000-char username/price) — server
  survives all of it and remains responsive afterward. 7/7 pass.
- **TCP scalability test**: the client harness establishes and holds open
  64,508 real TCP connections against the live server, all on
  `127.0.0.1`, with the connection count bounded by the file-descriptor and
  ephemeral-port limits described above rather than by server capacity.
  All 64,508 clients completed registration and stayed connected in a
  ready state for the full 2-minute run, each sending periodic requests; 0
  failed. Aggregate throughput was ~164k requests/s sent, ~111k
  responses/s received.
  
## Performance (measured, not estimated)

All numbers below are from actual runs on the development machine (8-core,
4.4GHz) using the benchmark binaries in this repo (Google Benchmark for
microbenchmarks; custom TCP client harnesses for whole-server numbers). They
are relative/regression numbers for this machine and build, not a claim
about production hardware.

**In-process, no network** (`bench_engine_operations`, release build):

| Operation | Latency | Throughput |
|---|---|---|
| Order book insert | ~0.21 µs | ~4.9M/s |
| Order book lookup | ~0.014 µs | ~73M/s |
| Non-crossing new order (full path) | ~0.32 µs | ~3.2M/s |
| Exact-price cross (1 trade) | ~0.59 µs | ~1.71M/s |
| Cancel resting order | ~0.24 µs | ~4.16M/s |
| 50-unit order sweeping 10 price levels | ~2.14 µs | ~470k/s |
| User authentication | ~16.5 ns | ~60.8M/s |

**Whole-server, over real TCP** (mixed workload: new orders, cancels,
lookups, randomized aggressive/passive pricing), 8 concurrent client
connections, one request at a time per connection:

- Warm/steady-state (book pre-seeded to N resting orders, then measured):
  median latency stayed in the **37-50 µs** range from a 100-order book up
  to a 10,000,000-order book. p99 ranged from about **54-160 µs** across the
  tested tiers. Latency did not meaningfully degrade as the book grew, consistent with
  the expected logarithmic price-level lookup and constant-average-time ID
  indexing described in Architecture — actual matching cost still depends
  on how many orders/price levels a given order crosses, but that cost did
  not show up as book-size-dependent degradation in this workload.
- Cold-state (server starts empty, workload run continuously while the book
  grows from 0 to 1,000,000 orders): median latency also stayed flat
  around 42-54 µs, **but** average and tail latency (p99.9/p99.99) got
  much worse as cumulative order count grew — average climbed from ~46 µs
  early on to ~942 µs by 1,000,000 cumulative orders, with p99.99 around
  14.6 ms. Investigating this pointed at `GET_MY_ORDERS` and `GET_MY_TRADES`:
  they return every order/trade a user has ever placed, unbounded, and as
  a synthetic benchmark user accumulates hundreds of thousands of orders,
  those responses get large enough to dominate tail latency. Re-running the
  identical workload with those two commands weighted to 0% brought average
  latency down to ~52 µs and p99 down to ~65 µs even at the 1,000,000-order
  tier, confirming the cause.

The core matching/order-book operations scale flat with book size, but two
of the query endpoints do not, because they return unbounded result sets.
That's a real, known issue (see below), not something papered over.

## Known limitations

- **`GET_MY_ORDERS` / `GET_MY_TRADES` are unbounded.** They return a user's
  entire order/trade history with no pagination or limit. This is the
  direct cause of the tail-latency blowup above at scale. Fixing it would
  mean pagination or a cap, which I have not implemented yet.
- **No eviction of historical data.** `OrderBook` and `TradeBook` never
  remove old (filled/cancelled) entries — everything stays in memory for
  the life of the process. I considered pruning to a log-structured
  approach but decided against it for now: I want all order/trade history
  queryable without re-hydrating archived data, and haven't built that
  yet. A separate large-state run reached 50 million orders without a
  crash; memory consumption increased continuously through that run, as
  expected given that historical records are never evicted.
- **No persistence.** Everything is in RAM; a crash or restart loses all
  state. (A separate project of mine, a TCP key-value store, does have
  AOF-based persistence — this one currently doesn't.)
- **Plaintext passwords.** `UserBook` stores passwords as plaintext
  strings; this is explicitly called out as a placeholder in the code and
  would need a salted hash (e.g. Argon2/bcrypt) before this touched
  anything real.
- **Single global write lock.** `OrderProcessor` serializes all order
  submissions and cancellations behind one `shared_mutex`. Reads scale
  with concurrent shared-lock access, but writes do not — under heavy
  concurrent order flow, throughput is bounded by lock contention on this
  single mutex rather than by the matching logic itself. A sharded design
  (e.g. per-instrument engines) would be the natural next step if this
  needed to handle multiple instruments or higher write concurrency.
- **Username collisions are allowed by design.** Users are identified by
  server-assigned `user_id`, not username, so two users can register the
  same username. This was a deliberate simplification, not an oversight,
  but it means the protocol has no username-based lookup.
- **Single instrument, single process.** There's no multi-symbol routing
  and no clustering/sharding across processes.

## What I'd do next

- Bound `GET_MY_ORDERS` / `GET_MY_TRADES` (pagination or a max result size)
  — this is the clearest, highest-value fix given the benchmark data above.
- Move to a real password hash.
- Look at sharding the engine (e.g. by instrument) to remove the single
  global write lock as a bottleneck.
- Add a persistence/recovery story (write-ahead log, similar to the
  approach used in my key-value store project) if this needs to survive
  restarts.