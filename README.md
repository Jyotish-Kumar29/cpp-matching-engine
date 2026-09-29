# cpp-matching-engine

![Tests](https://github.com/Jyotish-Kumar29/cpp-matching-engine/actions/workflows/tests.yml/badge.svg)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

A single-instrument order-matching engine written in C++17, exposed over a custom TCP text protocol via a hand-rolled epoll event loop. Designed to explore order-book data structures, a mutex-free single-threaded engine, and network-server design from first principles, without external networking or matching libraries.

## What it is

- A price-time priority limit order book (single instrument) with matching,
  partial fills, and cancellation.
- A TCP server that speaks a small pipe-delimited text protocol
  (`REGISTER`, `LOGIN`, `NEW`, `CANCEL`, `GET_ORDER`, `GET_TRADE`,
  `GET_MY_ORDERS`, `GET_MY_TRADES`).
- A non-blocking, edge-triggered `epoll` event loop — one thread handles all
  connections and runs the whole engine; there is no thread-per-connection and no async framework.
- In-memory only. Nothing is persisted; a restart loses all state.

## Architecture

```
Server (epoll event loop, single thread)
  -> per-connection ClientState (read/write buffers, auth state)
  -> OrderProcessor (only ever called from the event-loop thread; no locks)
       -> MatchingEngine   (bids/asks as std::map<price, std::list<order_id>>,
                             unordered_map<order_id, iterator> for O(1) cancel)
       -> OrderBook        (unordered_map<order_id, Order>)
       -> TradeBook        (unordered_map<trade_id, Trade>)
       -> UserBook         (unordered_map<user_id, UserInfo>)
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
- The engine is single-threaded by design. `OrderProcessor` and everything
  under it are only ever called from the epoll event-loop thread, so there
  are no mutexes: requests are processed one at a time in arrival order, and
  reads (`GET_ORDER`, `GET_TRADE`, `GET_MY_ORDERS`, `GET_MY_TRADES`) always
  see the effects of every earlier write. The trade-off is that one slow
  request delays every connected client — see "Known limitations." An earlier
  version guarded the engine with a `shared_mutex` (and `UserBook` with its
  own); why that was removed, and what it did and didn't change, is recorded
  in [`docs/DESIGN.md`](docs/DESIGN.md).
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

The scalability test opens a large number of concurrent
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
- the TCP chaos and malformed-protocol test scripts, against a live server
  started in CI
- a scaled-down version of the connection-scalability test (10,000 clients /
  45s, rather than the 64,500 clients / 120s used for the number quoted
  below) — a real order of magnitude, enough to meaningfully exercise the
  same accept/read/write path, without the resource and flakiness risk of
  the full connection count on a shared runner

The full 64,500-client scalability run and the whole-server latency sweeps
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

### Security / authorization fixes (2026-09-29)

Interview-prep review surfaced three authorization gaps, all now fixed and
covered by regression tests:

- **`GET_ORDER` / `GET_TRADE` had no ownership check.** Any authenticated
  user could look up any order or trade by id (an IDOR). Fixed by comparing
  the caller's `user_id` against the order's owner (`GET_ORDER`) or against
  both the buyer and seller, resolved via `OrderBook::get_user_id`
  (`GET_TRADE`). The first pass at the `GET_TRADE` fix compared
  `trade.buy_order_id`/`sell_order_id` — which are *order* ids — directly
  against `user_id`; that bug was caught by a dedicated regression test
  (a genuinely unrelated third registered user probing the trade) before it
  shipped.
- **`CANCEL` leaked order existence.** It returned `UNAUTHORIZED` for
  someone else's order and `NOT_FOUND` for a nonexistent one, letting a
  client enumerate live order ids by attempting to cancel each. Both cases
  now return the identical `REJECT|CANCEL|NOT_FOUND`.
- **Failed `LOGIN` and oversized (`>64KB`) requests could drop their own
  rejection message.** Both called `close_connection()` immediately after
  queueing a response; if the socket send buffer was full (`EAGAIN`), the
  close discarded the still-buffered rejection before the client read it. A
  `pending_close` flag on `ClientState` now defers the close until the
  write-flush machinery confirms the buffer has fully drained, and a
  connection with `pending_close` set no longer processes further pipelined
  input from the same read.

See [`docs/PROTOCOLS.md`](docs/PROTOCOLS.md) for the resulting wire-format
changes (`ORDER_NOT_FOUND` → `ORDER|NOT_FOUND`; `CANCEL`'s `UNAUTHORIZED`
response removed) and [`docs/DESIGN.md`](docs/DESIGN.md) decisions 9-10 for
the full writeup.

Raw output of a complete local run (`./scripts/run/run_all.sh` — release,
ASan+UBSan, and TSan, plus chaos/malformed-protocol/scalability) is committed at
[`docs/tests_logs/all_tests_results_20260929_014436.log`](docs/tests_logs/all_tests_results_20260929_014436.log),
unedited, for anyone who wants the exact numbers rather than the summary
below. Two earlier runs are kept alongside it for comparison: the last run
before the authorization/deferred-close fixes above
([`20260919_151306`](docs/tests_logs/all_tests_results_20260919_151306.log))
and the last run from before the mutexes were removed
([`20260830_190625`](docs/tests_logs/all_tests_results_20260830_190625.log)).

- **105 unit/integration tests** (GoogleTest) covering the order book,
  trade book, user book, matching logic (price-time priority, partial
  fills, multi-level sweeps, cancel/authorize paths, self-trade handling), the protocol parser,
  and full request/response flows over a real socket. Five tests were
  added on 2026-09-29 for the authorization and deferred-close fixes above
  (three unit-level ownership tests, two integration-level deferred-close
  tests).
- The same 105 tests are also run under **AddressSanitizer + UndefinedBehaviorSanitizer** (memory errors, undefined behavior) and **ThreadSanitizer** — all pass in both configurations. The engine is single-threaded, so TSan is kept as a regression guard for the test harness and for any future threading changes, not as proof of engine-level race freedom.
- **Self-trade coverage**: matching tests now explicitly cover skipping a same-user resting order, preserving later liquidity, and avoiding an unbounded same-user queue.
- **Chaos tests** against the real socket layer: byte-by-byte "drip feed"
  delivery, requests split across writes (including split across the
  server's 1024-byte read buffer), pipelined requests in one `send()`,
  half-close behavior, an oversized/unterminated request, and (added
  2026-09-29) a probabilistic regression check that no pipelined command
  is ever processed on a connection already scheduled to close. 15/15 pass.
- **Malformed-protocol fuzzing**: random bytes, random printable strings,
  null bytes, oversized fields (10,000-char username/price) — server
  survives all of it and remains responsive afterward. 7/7 pass.
- **TCP scalability test**: the client harness establishes and holds open
  64,500 real TCP connections against the live server, all on
  `127.0.0.1`, with the connection count bounded by the file-descriptor and
  ephemeral-port limits described above rather than by server capacity.
  All 64,500 clients completed registration and stayed connected in a
  ready state for the full 2-minute run, each sending periodic requests; 0
  failed. Aggregate throughput was ~147k requests/s sent, ~95k
  responses/s received in the 2026-09-29 run (see Known limitations for
  what that gap means; the exact ratio varies run to run with machine
  load — see `docs/DESIGN.md` methodology notes).
  
## Performance (measured, not estimated)

All numbers below are from the 2026-09-19 run (log linked above) on the
development machine (8-core) using the benchmark binaries in this repo (Google Benchmark for
microbenchmarks; custom TCP client harnesses for whole-server numbers). They
are relative/regression numbers for this machine and build, not a claim
about production hardware. The CPU clock Google Benchmark reports varies
between runs and several microbenchmarks show 10-30% run-to-run variance, so
treat small differences as noise.

**In-process, no network** (`bench_engine_operations`, release build):

| Operation | Latency | Throughput |
|---|---|---|
| Order book insert | ~0.07 µs | ~14.4M/s |
| Order book lookup | ~0.005 µs | ~197M/s |
| Non-crossing new order (full path) | ~0.16 µs | ~6.5M/s |
| Exact-price cross (1 trade) | ~0.54 µs | ~1.87M/s |
| Cancel resting order | ~0.23 µs | ~4.38M/s |
| 50-unit order sweeping 10 price levels | ~1.81 µs | ~559k/s |
| User authentication | ~3.0 ns | ~330M/s |

Lookup and authentication are single-operation microbenchmarks on a warm
cache; read them as best-case figures.

**In-process latency** (`order_processing_latency`, one thread, no network):
median ~0.16 µs, p99 ~1.0-1.2 µs, p99.9 ~2.7-3.1 µs from 100k to 10M orders.
Rare outliers grow with book size — max ~13.7 ms at 1M orders and ~118 ms at
10M (see Known limitations).

**Whole-server, over real TCP** (mixed workload: new orders, cancels,
lookups, randomized aggressive/passive pricing), 8 concurrent client
connections, one request at a time per connection:

- Warm/steady-state (book pre-seeded to N resting orders, then measured):
  median latency stayed in the **37-51 µs** range from a 100-order book up
  to a 10,000,000-order book. p99 ranged from about **43-65 µs** across the
  tested tiers. Latency did not meaningfully degrade as the book grew, consistent with
  the expected logarithmic price-level lookup and constant-average-time ID
  indexing described in Architecture — actual matching cost still depends
  on how many orders/price levels a given order crosses, but that cost did
  not show up as book-size-dependent degradation in this workload.
- Cold-state (server starts empty, workload run continuously while the book
  grows from 0 to 1,000,000 orders): median latency also stayed flat
  around 39-54 µs, **but** average and tail latency (p99.9/p99.99) got
  much worse as cumulative order count grew — average climbed from ~41 µs
  early on to ~872 µs by 1,000,000 cumulative orders, with p99.99 around
  13.2 ms. Investigating this pointed at `GET_MY_ORDERS` and `GET_MY_TRADES`:
  they return every order/trade a user has ever placed, unbounded, and as
  a synthetic benchmark user accumulates hundreds of thousands of orders,
  those responses get large enough to dominate tail latency. Re-running the
  identical workload with those two commands weighted to 0% brought average
  latency down to ~43 µs and p99 down to ~56 µs even at the 1,000,000-order
  tier, confirming the cause. Overall run throughput was ~9.6k req/s with
  those commands enabled and ~187k req/s without.

The core matching/order-book operations scale flat with book size, but two
of the query endpoints do not, because they return unbounded result sets.
That's a real, known issue (see below), not something papered over.

Removing the mutexes cut lock-dominated in-process operations by 2-5x (e.g.
insert ~0.21 → ~0.07 µs) and the in-process median by ~40%, but left the tail
(p99 and above) and the `GET_MY_*` problem unchanged. That comparison is
across two runs on different days, not a controlled A/B; details and caveats
are in [`docs/DESIGN.md`](docs/DESIGN.md).

## Known limitations

- **`GET_MY_ORDERS` / `GET_MY_TRADES` are unbounded.** They return a user's
  entire order/trade history with no pagination or limit. This is the
  direct cause of the tail-latency blowup above at scale, and because the
  engine is single-threaded, a large response holds up every other connection
  while it is built. Fixing it would mean pagination or a cap, which I have
  not implemented yet.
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
- **Single-threaded engine.** Matching, queries, and network I/O all run on
  one event-loop thread, so throughput is bounded by one core and any slow
  request (an unbounded `GET_MY_ORDERS` response, a large container resize)
  delays every connected client. Using more cores would mean sharding (e.g.
  one single-threaded engine per instrument), not adding locks back.
- **Rare large latency spikes at very large book sizes.** In-process max
  latency grows with the number of orders held (~13.7 ms at 1M, ~118 ms at
  10M) and did not change when the mutexes were removed, so it is not lock
  related. Container growth/rehashing is the suspected cause; not yet
  confirmed.
- **The scalability test doesn't require responses to drain.** It passes on
  connection health (0 failed clients). In the 2026-09-29 run 18.07M
  requests had been sent and 11.70M responses received (~35% outstanding)
  at the point the run ended; the equivalent 2026-09-19 run showed ~23%
  outstanding. Both are consistent with a saturated single-threaded server
  under sustained 64,500-client load — the gap is not a leak, since request
  processing capacity (~150k ops/s, matching the in-process throughput
  benchmarks) is the bottleneck and responses queue in per-connection
  buffers rather than being dropped — but the exact percentage varies
  run to run with machine load, and whether those output buffers stay
  bounded indefinitely under sustained overload (rather than just for a
  2-minute run) is not yet verified.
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
- Look at sharding the engine (e.g. by instrument), one single-threaded
  engine per core, if it needs to use more than one core — without
  reintroducing shared locks.
- Investigate the latency spikes at very large book sizes (e.g. `reserve()`
  up front, or a chunked store indexed by the sequential IDs).
- Add a debug-build assertion that the engine is only called from the thread
  that created it, so the single-thread rule is checked rather than assumed.
- Add a persistence/recovery story (write-ahead log, similar to the
  approach used in my key-value store project) if this needs to survive
  restarts.