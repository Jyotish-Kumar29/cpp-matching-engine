# Matching Engine — Protocol Quick Guide

A practical guide to talking to the server: connect, log in, trade. For
exhaustive edge-case behavior (malformed input, framing internals, etc.)
see `PROTOCOL.md` — this doc is the "how do I use it" version.

## The basics

- Connect over TCP to the server's host/port.
- Every message you send and every response you get back is **one line of
  text ending in `\n`**.
- Fields within a line are separated by `|` (pipe).
- You can send several requests back-to-back without waiting for each
  response (pipelining) — the server replies to each one, in the order you
  sent them.

```
REQUEST|FIELD|FIELD|...\n
```

## Step 1 — Connect and identify yourself

Every new connection starts unauthenticated. You must either **register**
a new user or **log in** as an existing one before anything else works.

### Register a new user
```
> REGISTER|alice|mypassword
< REGISTER_OK|1
```
The number after `REGISTER_OK|` is your new `user_id` — save it, you'll
need it to log back in later. Registering always succeeds and always
creates a brand-new user (no "username taken" check), so pick a name you
won't mind duplicating.

⚠️ Usernames may not contain `|`. A password may contain `|` — everything
after the first `|` following your username is taken as the password
verbatim, so `REGISTER|alice|my|weird|pass` registers user `alice` with
password `my|weird|pass`. Usernames cannot contain `|` — anything you put
before the second `|` becomes (part of) the username instead.

### Log in as an existing user
```
> LOGIN|1|mypassword
< AUTH_OK|1
< Hi alice
```
Note: a successful login sends **two lines** back. Read both.

If your `user_id` or password is wrong:
```
> LOGIN|1|wrongpassword
< AUTH_REJECT|INVALID_CREDENTIALS
< CLOSING_CONNECTION...
```
...and the server closes the connection once both lines have been sent.
Reconnect and try again — there's no retry on the same socket.

Once you're registered or logged in, your connection is authenticated for
its entire lifetime. There's no logout and no switching users — open a new
connection for that.

---

## Step 2 — Trade

### Place an order
```
NEW|<BUY or SELL>|<price>|<qty>|<your_own_id>
```
`<your_own_id>` is a number **you** choose to tag this order with — use it
to match the response back to the request you sent (important once you
start pipelining several orders at once).

```
> NEW|BUY|100|10|1
< ACK|1|1|NEW|0|10
```

Reading the ACK: `ACK|<your_own_id>|<server_order_id>|<status>|<qty_filled>|<qty_remaining>`

- `<your_own_id>` — exactly what you sent, so you know which order this is.
- `<server_order_id>` — the id the *server* assigned this order. Use this
  one (not your own id) for `CANCEL` and `GET_ORDER`.
- `<status>` — `NEW` (nothing matched, fully resting), `PARTIAL` (some
  filled, rest resting), or `FILLED` (fully matched immediately).
- `<qty_filled>` / `<qty_remaining>` — self-explanatory.

If your order crosses the book, it fills immediately:
```
> NEW|SELL|100|10|1     (someone else is resting a BUY at 100)
< ACK|1|2|FILLED|10|0
```

### Cancel an order
Use the **server-assigned** order id from the ACK, not your own id:
```
> CANCEL|2
< CANCEL_ACK|2
```
Possible failures instead of `CANCEL_ACK`:
```
REJECT|CANCEL|NOT_FOUND               # no such order, OR it's not your order
REJECT|CANCEL|ALREADY_TERMINAL        # already filled or already cancelled
```
⚠️ Cancelling someone else's order id now returns the **same**
`REJECT|CANCEL|NOT_FOUND` as a genuinely nonexistent id — the server
deliberately doesn't distinguish "not yours" from "doesn't exist," so you
can't probe which order ids exist by cancelling them.

### List your own orders
```
> GET_MY_ORDERS
< ORDER_LIST|2|1|3
```
`2` is the count, `1|3` are your order ids (in the order you placed them).
If you have none:
```
< NO_ORDERS
```

### List your own trades
```
> GET_MY_TRADES
< TRADE_LIST|1|5
```
If you have none:
```
< NO_TRADES_HAPPENED
```

### Look up a specific order
```
> GET_ORDER|2
< ORDER_INFO|2|100|10|0|FILLED|2026-08-29 14:03:11
```
Fields: `order_id|price|qty_original|qty_remaining|status|timestamp`.

You can only look up **your own** orders. Someone else's order id — or one
that doesn't exist at all — both come back as:
```
< ORDER|NOT_FOUND
```

### Look up a specific trade
```
> GET_TRADE|5
< TRADE_INFO|5|3|7|100|10|2026-08-29 14:03:11
```
Fields: `trade_id|buy_order_id|sell_order_id|price|quantity|timestamp`.

You can look this up if you were the **buyer or the seller** in the trade.
Anyone else — or a trade id that doesn't exist — gets:
```
< TRADE|NOT_FOUND
```

---

## Command cheat sheet

| You send | You get back (success) | Meaning |
|---|---|---|
| `REGISTER\|<name>\|<pass>` | `REGISTER_OK\|<user_id>` | Create a new user, log in as them |
| `LOGIN\|<user_id>\|<pass>` | `AUTH_OK\|<user_id>` + `Hi <name>` | Log in as an existing user |
| `NEW\|<BUY\|SELL>\|<price>\|<qty>\|<your_id>` | `ACK\|<your_id>\|<order_id>\|<status>\|<filled>\|<remaining>` | Place an order |
| `CANCEL\|<order_id>` | `CANCEL_ACK\|<order_id>` | Cancel one of your resting orders |
| `GET_MY_ORDERS` | `ORDER_LIST\|<count>\|<id>\|<id>...` or `NO_ORDERS` | List your order ids |
| `GET_MY_TRADES` | `TRADE_LIST\|<count>\|<id>\|<id>...` or `NO_TRADES_HAPPENED` | List your trade ids |
| `GET_ORDER\|<order_id>` | `ORDER_INFO\|<id>\|<price>\|<qty_orig>\|<qty_rem>\|<status>\|<time>` or `ORDER\|NOT_FOUND` | Look up your own order |
| `GET_TRADE\|<trade_id>` | `TRADE_INFO\|<id>\|<buy_order_id>\|<sell_order_id>\|<price>\|<qty>\|<time>` or `TRADE\|NOT_FOUND` | Look up a trade you were party to |

**Rejections** all start with `REJECT|` followed by a reason:

| Prefix | When |
|---|---|
| `REJECT\|INVALID_INPUT\|INVALID_SIDE` | `NEW`'s side wasn't `BUY`/`SELL` |
| `REJECT\|INVALID_INPUT\|PRICE_...` | bad `price` field |
| `REJECT\|INVALID_INPUT\|QUANTITY_...` | bad `qty` field (including `qty=0`) |
| `REJECT\|INVALID_INPUT\|CLIENT_ORDER_ID_...` | bad `your_id` field |
| `REJECT\|INVALID_INPUT\|ORDER_ID_...` | bad order id on `CANCEL`/`GET_ORDER` |
| `REJECT\|INVALID_INPUT\|TRADE_ID_...` | bad trade id on `GET_TRADE` |
| `REJECT\|CANCEL\|NOT_FOUND` | order doesn't exist, or it isn't yours |
| `REJECT\|CANCEL\|ALREADY_TERMINAL` | cancelling an order already filled/cancelled |

Other things you might see:

| Response | Meaning |
|---|---|
| `AUTH_REJECT\|UNKNOWN_COMMAND` | you sent a trading command before logging in |
| `AUTH_REJECT\|INVALID_CREDENTIALS` + `CLOSING_CONNECTION...` | bad login (connection then closes) |
| `INVALID_COMMAND.` | unrecognized command or empty line |
| `REQUEST IS TOO LONG` | you sent >64KB without a newline (connection then closes) |

Every numeric field (`price`, `qty`, ids) must be a plain non-negative
integer — no `+`, no leading/trailing spaces, no decimals. The `_...`
suffix on `INVALID_INPUT` rejections tells you exactly what was wrong:
`EMPTY_FIELD`, `NEGATIVE_NOT_ALLOWED`, `PLUS_SIGN_NOT_ALLOWED`,
`NOT_A_NUMBER`, `NUMBER_TOO_LARGE`, or `TRAILING_JUNK`.

---

## Example session, start to finish

```
> REGISTER|alice|hunter2
< REGISTER_OK|1

> NEW|SELL|100|10|1
< ACK|1|1|NEW|0|10          # resting, nothing to match against yet

> GET_MY_ORDERS
< ORDER_LIST|1|1

> NEW|BUY|100|4|2
< ACK|2|2|FILLED|4|0        # fully filled against order 1

> GET_MY_TRADES
< TRADE_LIST|1|1

> GET_ORDER|1
< ORDER_INFO|1|100|10|6|PARTIAL|2026-08-29 14:10:02   # 6 remaining after the partial fill

> CANCEL|1
< CANCEL_ACK|1
```

## Tips

- **Always tag orders with your own id and read it back from the ACK.**
  It's the only reliable way to match a response to a request once you
  start sending multiple orders without waiting for each reply.
- **Use the server's `order_id` (2nd field of the ACK), not your own id,**
  for `CANCEL`/`GET_ORDER` — they're different numbers and mixing them up
  is the most common integration mistake.
- **`GET_ORDER`, `GET_TRADE`, and `CANCEL` only work on things you own or
  were party to.** Anything else looks identical to "doesn't exist" —
  don't rely on the response to distinguish the two.
- You can send several requests in one write (pipelining) — you'll get
  back the same number of responses, in the same order you sent them.
- Don't assume you'll get exactly one `recv()` per response, especially
  for large replies like a long `GET_MY_ORDERS` list — read until you've
  seen a trailing `\n`.