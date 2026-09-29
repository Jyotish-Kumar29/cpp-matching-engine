# Design notes and decision log

Last updated: 2026-09-29 (authorization fixes and deferred-close fix, interview
prep review; see decisions 9-10). Previously updated 2026-09-19 (after
removing the mutexes and re-running the full suite).

This document records the main design decisions in `cpp-matching-engine`, the
problems found along the way, and the trade-offs accepted. The README says
*what* the system is and how it performs; this file says *why* it looks the way
it does and what is still open. Each entry has a status:

- **Accepted**: decided and implemented.
- **Open**: a known problem, not fixed yet.
- **Proposed**: an idea that has not been built or measured.

| # | Decision / problem | Status |
|---|---|---|
| 1 | Single-threaded, edge-triggered `epoll` server | Accepted |
| 2 | Remove all mutexes; the event-loop thread owns the engine | Accepted |
| 3 | Keep all order/trade history in memory; no eviction | Accepted (with a known cost) |
| 4 | `GET_MY_ORDERS` / `GET_MY_TRADES` return unbounded results | **Open** |
| 5 | Rare large latency spikes at very large book sizes | **Open** (cause unconfirmed) |
| 6 | Order book data structures and self-trade handling | Accepted |
| 7 | Identity by `user_id`; usernames are not unique | Accepted |
| 8 | Plaintext passwords, no persistence, single instrument | Accepted limitations |
| 9 | `GET_ORDER`/`GET_TRADE`/`CANCEL` authorization gaps (IDOR + existence oracle) | Fixed 2026-09-29 |
| 10 | Rejection message could be dropped on close under `EAGAIN` | Fixed 2026-09-29 |

Sections after the log cover benchmark methodology and its weaknesses (read this
before quoting any number) and a before/after comparison for the mutex removal.

---

## 1. Single-threaded, edge-triggered `epoll` server

**Context.** The original server used blocking I/O with one thread per
connection. That scales poorly to C10k-scale connection counts (thread stacks,
scheduler load), which was a goal of the project.

**Decision.** One `epoll` instance, edge-triggered, non-blocking sockets, one
thread. Per-connection `ClientState` holds read/write buffers and auth state.
Partial reads and writes are buffered manually, and `EPOLLOUT` is toggled on and
off depending on whether a connection has pending output (backpressure). The
multi-step interactive login was simplified to single-line `REGISTER` / `LOGIN`
messages, so every interaction is one line in, one line out.

**Consequences.**
- Held 64,500 concurrent connections with 0 failed clients in the local
  scalability run.
- Edge-triggered mode means every readiness event must be drained until
  `EAGAIN`; this is where the chaos tests earn their keep (drip-feed,
  fragmentation across the 1024-byte read buffer, pipelining, half-close).
- One thread means **one slow request delays every client** (head-of-line
  blocking). This is the root of problems 4 and 5 below.
- Throughput is bounded by one core. Using more cores means sharding, not locks
  (see decision 2).

## 2. Remove all mutexes; the event-loop thread owns the engine

**Context.** After the move to `epoll`, only the event-loop thread called into
the engine, but `OrderProcessor` still guarded it with a `shared_mutex` (unique
lock for writes, shared lock for reads) and `UserBook` had its own. Keeping them
cost cycles on every operation and kept a class of bug alive: at one point
`GET_MY_ORDERS` / `GET_MY_TRADES` read from `UserBook` under its own mutex,
bypassing the engine's lock, so a trade recorded under one lock was not
guaranteed to be visible to a read guarded by the other. That was fixed by
routing those reads through `OrderProcessor`, but a design with two locks over
related data invites the same mistake again.

The old multi-threaded benchmark also showed the lock design did not scale:
`BM_ThreadedSubmission` time per iteration rose from 0.041 ms at 1 thread to
1.16 ms at 8 (about 28x for 8x the threads; I have not checked how the work per
iteration scales, so treat this as a signal, not a proof).

**Decision.** Remove every mutex. `OrderProcessor` and everything under it are
called only from the event-loop thread. Requests are processed one at a time in
arrival order, so a read always sees every earlier write.

**What was removed from the suite.** The five `Concurrent*` tests
(`UserBookTest.ConcurrentRegistrations`, `UserBookTest.ConcurrentRecordOrders`,
`MatchingEngineTest.ConcurrentOrdersAreThreadSafe`,
`OrderProcessorTest.ConcurrentOrderSubmission`,
`OrderProcessorTest.ConcurrentGetOperations`), the concurrency stress test, the
UserBook stress test, and `BM_ThreadedSubmission`. Tests went from 105 to 100
and test suites from 7 to 5. Everything remaining passes in the release,
ASan+UBSan and TSan builds.

**What it bought.** Lock-dominated in-process operations got 2-5x faster and
the in-process median dropped ~40% (numbers in the appendix). It did **not**
change the tail: p99 and above, and the maximum latency at 10M orders (about
117 ms before and after), are unchanged. So the locks were a fixed tax on
typical operations, and the tail has a different cause (decision 5).

**Consequences and trade-offs.**
- The engine can no longer be called from multiple threads. Scaling beyond one
  core means sharding (for example one single-threaded engine per instrument),
  not putting locks back.
- The single-thread rule is now a convention, not something enforced.
  *Proposed:* a debug-build assertion that records the constructing thread's id
  and checks it on every public entry point, so a violation fails loudly in
  every build instead of relying on a sanitizer to happen to catch a race.
- **ThreadSanitizer is kept** as a regression guard for the test harness (the
  client/server tests appear to start the server in-process, alongside the test
  thread) and for
  any future threading changes. It no longer has multi-threaded engine tests to
  examine, so a green TSan run must not be described as proof that the engine is
  race-free. ASan+UBSan remain the more valuable sanitizers here.
- Not every improvement seen after this change can be credited to it. See the
  caveats in the appendix.

## 3. Keep all order/trade history in memory; no eviction

**Context.** During C10k-scale load testing the server crashed at roughly 80
seconds under sustained load, traced to unbounded memory growth: `OrderBook` and
`TradeBook` never evict entries.

**Options considered.** Prune filled/cancelled entries, or archive them to a
log and re-hydrate on query.

**Decision.** Do not prune or archive. A stated requirement is that all order
and trade data stays queryable for all time, and re-loading log files into RAM
on query was judged too complex for this stage.

**Consequences.** Memory grows with every order for the life of the process. A
separate 50M-order run completed, with memory rising continuously. The ceiling is
available RAM, and there is no persistence (decision 8), so a restart loses
everything. Revisit if the requirement changes or if a persistence layer
(write-ahead log, as in the TCP key-value store project) is added, since that
would also give a natural place for archived data.

## 4. `GET_MY_ORDERS` / `GET_MY_TRADES` return unbounded results (Open)

**Problem.** These commands return every order/trade a user has ever placed.
The whole-server cold-state benchmark shows what that does at scale (tier:
100,001 to 1,000,000 cumulative orders, Sep 19 run):

| Workload | Avg | Median | p99 | Max | Throughput |
|---|---|---|---|---|---|
| Default (5% of requests are `GET_MY_*`) | 872 µs | 54 µs | 6.8 ms | 21.7 ms | 9.6k req/s |
| `GET_MY_*` weighted to 0% | 43 µs | 41 µs | 56 µs | 19 ms | 187k req/s |

Five percent of requests cost roughly a 19x drop in throughput. The median
stays flat while p90 and above blow up, which is the signature of a few very
expensive requests stalling everything queued behind them. On a single thread
that is exactly what a multi-megabyte response built on the event-loop thread
does. That mechanism is the likely cause, but it has not been confirmed by
timing the two commands in isolation.

The steady-state benchmark does not show the problem, most likely because its
setup orders do not build up a per-user history the way the cold-state run does.
Only the cold run exposes it.

**Options (not implemented).**
- *Hard cap on result size.* Simplest; needs a way to say "there is more".
- *Pagination* (for example a starting order id plus a limit). Needs a protocol
  change and client changes, but bounds every response.
- *Chunked responses.* Build and write the response a slice at a time across
  event-loop iterations so other connections are served in between. Keeps the
  protocol, but adds per-connection state and does not bound total work.

**Status.** Open. Bounding the result set is the first item under "What I'd do
next" in the README.

## 5. Rare large latency spikes at very large book sizes (Open)

**Observation.** In-process, single-threaded, no network
(`order_processing_latency`): the median is ~0.16 µs and p99 ~1.0-1.2 µs at every
size, but the maximum grows with the number of orders held: about 1.8 ms at
100k, ~14 ms at 1M and ~118 ms at 10M. Removing the mutexes did not change these
maxima, so they are not lock related.

**Suspected cause.** Container growth: rehashing of `unordered_map`s
(`OrderBook`, `TradeBook`, the order-id index) or reallocation of large vectors
(per-user order/trade lists). Not confirmed.

**Why it matters.** On a single thread, a 118 ms stall freezes every connected
client, not just the request that triggered it.

**Options (not implemented).** `reserve()` up front; a chunked or deque-style
store indexed directly by the sequential order/trade ids (no hashing, no bulk
rehash); tuning `max_load_factor`. To confirm first: count rehashes, or
timestamp individual inserts and see whether the outliers line up with growth.

## 6. Order book data structures and self-trade handling

**Decision.** Bids and asks are `std::map<price, std::list<order_id>>`, with an
`unordered_map<order_id, list::iterator>` for O(1) average cancel.

**Why.** Ordered price levels give O(log levels) best-price lookup; a list per
level gives price-time priority; the iterator index avoids scanning levels on
cancel.

**Trade-offs.** Lists and tree nodes mean pointer chasing and per-node
allocation. Flat structures (arrays indexed by price tick, intrusive lists,
pooled nodes) could be faster and are not evaluated. Match and cancel are already
~0.2-0.5 µs in-process, and over TCP the engine is well under 1% of request
latency (see methodology), so this is not the bottleneck today.

**Self-trades.** An incoming order never matches a resting order from the same
user. The resting order is skipped in place (the level's list is walked with an
iterator rather than always popping the front), so it stays on the book and can
still match a different user's order later. If no other liquidity exists, both
orders end up unfilled. Covered by tests for skipping, for preserving later
liquidity, and for never building an unbounded same-user queue.

## 7. Identity by `user_id`; usernames are not unique

**Decision.** Users are identified and authenticated by the server-assigned
`user_id`, which the user must remember (`LOGIN|<user_id>|<password>`).
Usernames are labels only and collisions are allowed.

**Consequences.** Collisions cannot affect identity or order routing. The cost
is that the protocol has no username-based lookup. Deliberate simplification.

## 8. Plaintext passwords, no persistence, single instrument

Accepted limitations, all called out in the README:
- `UserBook` stores passwords as plaintext (a placeholder). Needs a salted hash
  (Argon2 or bcrypt) before this touches anything real.
- Everything is in RAM; a crash or restart loses all state.
- One instrument, one process. No multi-symbol routing, no clustering.

## 9. `GET_ORDER`/`GET_TRADE`/`CANCEL` authorization gaps (Fixed 2026-09-29)

**Problem.** Found during interview-prep review, not by a user or a fuzzer.
Three related gaps:

- `GET_ORDER` and `GET_TRADE` had no ownership check at all — any
  authenticated user could look up any order or trade by id (an IDOR:
  insecure direct object reference). Order and trade ids are sequential
  from 1, so both were trivially enumerable.
- `CANCEL` checked ownership correctly but leaked the check's *result*:
  `UNAUTHORIZED` (order exists, not yours) and `NOT_FOUND` (doesn't exist)
  produced different wire responses, so a client could still learn which
  order ids exist by attempting to cancel each one — an existence oracle,
  even with cancellation itself correctly blocked.

**Decision.** `GET_ORDER` compares `order.user_id` against the caller.
`GET_TRADE` compares the caller against both the trade's buyer and seller,
resolved via `OrderBook::get_user_id(order_id)` — **not** by comparing
`trade.buy_order_id`/`sell_order_id` against `user_id` directly, which was
the bug in the first draft of this fix (order ids and user ids are separate
counters that both start at 1; comparing them directly is nonsense that
happens to sometimes look right). `CANCEL`'s wire response for
`UNAUTHORIZED` was changed to be byte-identical to `NOT_FOUND`
(`REJECT|CANCEL|NOT_FOUND`), closing the oracle without changing the actual
authorization logic in `OrderProcessor::handle_cancel`, which still
correctly returns `UNAUTHORIZED` internally.

**How the `GET_TRADE` bug was caught.** A regression test using a genuinely
separate third registered user (not just "some other number") to probe a
trade between two other users — the naive "reuse `test_user_id` and one
other" test shape would not have caught it, since a coincidental id match
is exactly the failure mode. This is recorded here because it's a good
example of a test that looks like it covers a case but doesn't, versus one
that actually would catch the bug it's meant to guard against.

**Consequences.** Wire-format change: `GET_ORDER`'s not-found response
changed from `ORDER_NOT_FOUND` to `ORDER|NOT_FOUND` (for consistency with
`GET_TRADE`'s existing `TRADE|NOT_FOUND`, and to keep the "denied" and
"doesn't exist" cases identical). `CANCEL`'s `UNAUTHORIZED` response no
longer appears on the wire at all. See `docs/PROTOCOLS.md` for the updated
reference. Three new unit tests (`test_server_protocol.cpp`) cover: a
stranger's `GET_ORDER` response is byte-identical to a nonexistent id; both
trade participants can read a shared trade and a genuine third party cannot;
a stranger's `CANCEL` response is byte-identical to a nonexistent id.

## 10. Rejection message could be dropped on close under `EAGAIN` (Fixed 2026-09-29)

**Problem.** Failed `LOGIN` and oversized (`>64KB`, no newline) requests
both called `close_connection(fd)` immediately after `queue_write`ing a
rejection message. `queue_write` attempts a synchronous flush, but if the
socket's send buffer was full at that moment (`EAGAIN`), the flush leaves
bytes in `ClientState::write_buf` and returns without sending them — and
the immediately-following `close_connection` discards `write_buf` and closes
the fd regardless. In the common case (small message, buffer not full) the
message still gets out, purely because it never hits `EAGAIN`; the bug only
surfaces under load or against a client that is slow to read.

**Decision.** Added `bool pending_close` to `ClientState`. Call sites that
want to reject-and-disconnect set `pending_close = true` *before* calling
`queue_write`, then return without calling `close_connection` themselves.
`queue_write` and the `EPOLLOUT` handler in the epoll loop both check
`pending_close` after a successful flush and close the connection there —
so the close always happens exactly once, only after the buffer has
actually drained, on whichever path (synchronous or deferred) got there
first.

**A related gap found while testing this fix.** A connection with
`pending_close` set but not yet drained would still have further buffered
lines parsed on the same or a later `EPOLLIN` event — for example, a bad
`LOGIN` immediately followed by a pipelined `NEW` in the same `send()`
could, in principle, still be acted on before the deferred close fires.
Fixed with a guard immediately after resolving `ClientState` in the epoll
loop: `if (cs.pending_close) { continue; }`, so a connection scheduled to
close processes no further input at all. Covered by a probabilistic chaos
test (`TCP_chaos_test.py`, test 10) that repeatedly pipelines a bad `LOGIN`
plus a `NEW` in one write and asserts no `ACK` is ever observed; forcing the
underlying `EAGAIN` race deterministically would require shrinking
`SO_SNDBUF` in a debug build, judged not worth the complexity for this
project's stage.

**A close-path detail surfaced during testing, not a bug.** A test that
sends a large oversized burst (70KB, well past the 65KB threshold) can
observe the connection close as either a clean FIN (`recv() == 0`) or an
RST (`ECONNRESET`), depending on how much of the burst the server had
drained via `read()` before the threshold fired and `close_connection` ran.
Linux sends RST rather than FIN when a socket is closed with unread bytes
still sitting in its receive buffer. Both outcomes mean "connection is
gone" from the client's side; the integration test accepts either.

**Consequences.** No wire-format change — the same messages are sent, just
reliably now. Two new integration tests
(`ServerClientTest.FailedLoginDeliversBothLinesBeforeClosing`,
`ServerClientTest.OversizedRequestDeliversWarningBeforeClosing`) assert the
rejection is fully readable before the socket closes.

---

## Benchmark and test methodology: known weaknesses

These are the things to keep in mind (and to be honest about in an interview)
before quoting a number from this repo.

- **The engine is a tiny part of whole-server latency.** In-process, an order
  takes ~0.16 µs at the median. Over loopback TCP the median request takes
  40-50 µs. Well over 99% of that is syscalls, the network stack and the load
  generator, not the engine.
- **Load generator and server share one 8-core machine** and talk over
  `127.0.0.1`. Whole-server numbers are relative, not absolute.
- **Steady-state tail percentiles are not meaningful.** Each tier has 5,000
  samples, so p99.9 rests on about 5 samples and p99.99 is effectively the
  maximum. Spikes like ~667 µs at a single tier are noise at that sample size.
  Use median and p99 from those tables.
- **Cold-state and steady-state answer different questions.** Cold-state grows
  per-user history and exposes problem 4; steady-state pre-seeds a book and does
  not.
- **Run-to-run noise is large on some microbenchmarks** (coefficient of
  variation 10-30% on several), and the CPU clock Google Benchmark reports
  varies between runs. Sanitizer benchmark builds are flagged DEBUG and are not
  comparable to the release numbers.
- **Lookup (~5 ns) and authentication (~3 ns) are best-case figures**:
  single-operation microbenchmarks on a warm cache.
- **Script label bug.** The cold-latency runner prints "16 connections" in its
  header, while the benchmark itself reports and uses 8.
- **The scalability test passes on connection health, not response
  completeness.** At the end of the Sep 19 run, 28.05M requests had been sent
  and 21.71M responses received (about 23% outstanding, down from about 32% on
  Aug 30). That is consistent with a saturated single-threaded server, but
  whether per-connection output buffers stay bounded under overload is not yet
  verified. Given the earlier crash from unbounded memory growth (decision 3),
  this is worth checking: confirm buffers are bounded and that responses drain
  after the clients stop.

## Appendix: before/after removing the mutexes

Aug 30 run (mutexes present) vs Sep 19 run (mutexes removed), release build.
Both logs are in `docs/tests_logs/`.

**Caveats first.** These are two runs on different days, not a controlled A/B.
The Aug 30 run printed Google Benchmark's "CPU scaling is enabled" warning and
the Sep 19 run did not, and the reported clock speeds differ. Only the in-process
numbers can plausibly be attributed to the mutexes: the server was already
single-threaded, so the lock was uncontended and cost on the order of 0.1-0.15 µs
per request (judging by the in-process deltas), which cannot explain a ~10 µs
shift in whole-server medians or a ~55% rise in scalability response rate. Either other changes landed alongside, or
the runs differ in ways the logs do not capture. To settle it, build the Aug 30
commit and run both back to back on the same machine in the same session.

**Microbenchmarks (mean)**

| Benchmark | Aug 30 | Sep 19 |
|---|---|---|
| Order book insert | 0.210 µs | 0.071 µs |
| Order book lookup | 0.014 µs | 0.005 µs |
| Non-crossing new order | 0.318 µs | 0.157 µs |
| Exact-price cross | 0.589 µs | 0.538 µs (within noise) |
| Cancel resting order | 0.242 µs | 0.228 µs (within noise) |
| 10-level sweep | 2.14 µs | 1.81 µs |
| User authentication | 16.5 ns | 3.0 ns |
| Order throughput | 3.45M/s | 6.19M/s |
| Trade throughput | 2.93M/s | 5.09M/s |
| Mixed workload | 4.36M/s | 6.69M/s |

Operations dominated by lock acquisition sped up a lot; operations dominated by
`std::map` / `std::list` / hash-table work barely moved. The authentication
change (16.5 to 3.0 ns) suggests roughly 15 ns per uncontended lock
acquisition; that is an inference, not a measurement.

**In-process latency (single thread, no network)**

| | Aug 30 | Sep 19 |
|---|---|---|
| Median @ 1M orders | 0.267 µs | 0.161 µs |
| p99 @ 1M | 1.170 µs | 1.081 µs |
| p99.9 @ 1M | 2.828 µs | 2.810 µs |
| Max @ 1M | 14.1 ms | 13.7 ms |
| Max @ 10M | 117.1 ms | 118.0 ms |

**Whole-server over TCP (tier 100,001 to 1,000,000 cumulative orders)**

| | Aug 30 | Sep 19 |
|---|---|---|
| Default workload: average | 942 µs | 872 µs |
| Default workload: p99 | 7.4 ms | 6.8 ms |
| Default workload: throughput | 8.9k req/s | 9.6k req/s |
| `GET_MY_*` disabled: average | 52.2 µs | 42.6 µs |
| `GET_MY_*` disabled: p99 | 64.7 µs | 55.5 µs |
| `GET_MY_*` disabled: throughput | 152k req/s | 187k req/s |

Steady-state medians are flat across both runs (roughly 37-51 µs). Steady-state
p99 tightened from about 54-160 µs to about 43-65 µs, but see the caveats above
before attributing that to the mutexes.

**Scalability (64,500 clients, 120 s)**

| | Aug 30 | Sep 19 |
|---|---|---|
| Failed clients | 0 | 0 |
| Requests sent | 20.7M (164k/s) | 28.1M (224k/s) |
| Responses received | 14.0M (111k/s) | 21.7M (173k/s) |
| Outstanding at exit | ~32% | ~23% |
| All clients ready at | ~91 s | ~81 s |

**Update, 2026-09-29 run (after the fixes in decisions 9-10; not a mutex
comparison, included here since it's the same benchmark).** The `GET_MY_*`
finding from decision 4 reproduced independently: default workload averaged
971 µs at the 100,001-1,000,000 order tier (8,654 req/s overall), workload
with `GET_MY_*` disabled averaged 50 µs (158,895 req/s) — consistent with,
though not identical to, the Sep 19 numbers (some run-to-run variance is
expected per the caveats above; the qualitative conclusion is unchanged).
Scalability: 18.07M requests sent (147k/s), 11.70M responses received
(95k/s), ~35% outstanding at exit — see Known Limitations in the README for
what that means. This run is committed at
`docs/tests_logs/all_tests_results_20260929_014436.log`.