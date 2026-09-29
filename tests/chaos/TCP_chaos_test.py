#!/usr/bin/env python3
"""
Raw-socket TCP chaos tests for the epoll-driven command loop.

These tests deliberately control byte-level TCP delivery instead of using
high-level send/receive helpers. This exercises fragmentation, pipelining,
partial requests, and half-close behavior that unit tests cannot cover.

Scenarios:
    1. Drip feed        - one byte per send(), with a small delay.
    2. Fragmentation    - one logical request split across multiple writes,
                          including a split across the server read-buffer
                          boundary and an isolated trailing newline.
    3. Pipelining       - multiple newline-terminated requests sent in one
                          write, requiring the server to extract multiple
                          commands from one read.

A successful NEW response has the form:

    ACK|<client_order_id>|<order_id>|<status>|<qty_filled>|<qty_remaining>

The tests match responses using client_order_id, which is known by the client.
The server-assigned order_id is not predictable when multiple tests share
a long-lived server instance.

Usage:
    python3 TCP_chaos_test.py [host] [port]
"""

import socket
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8080

PASSED = 0
FAILED = 0


def check(name, condition, detail=""):
    global PASSED, FAILED

    if condition:
        PASSED += 1
        print(f"  PASS: {name}")
    else:
        FAILED += 1
        print(f"  FAIL: {name}  {detail}")


def parse_ack(line):
    """Return parsed ACK fields, or None for an invalid ACK."""
    parts = line.strip().split("|")

    if len(parts) != 6 or parts[0] != "ACK":
        return None

    return {
        "client_order_id": parts[1],
        "order_id": parts[2],
        "status": parts[3],
        "qty_filled": parts[4],
        "qty_remaining": parts[5],
    }


def recv_until(sock, newline_count, timeout=5.0):
    """Read until the requested number of newline-terminated lines arrives."""
    sock.settimeout(timeout)

    buffer = b""

    while buffer.count(b"\n") < newline_count:
        chunk = sock.recv(4096)

        if not chunk:
            break

        buffer += chunk

    return buffer.decode(errors="replace")


def new_connection_and_login(user_name, password):
    """Register a fresh user and return the authenticated socket."""
    sock = socket.create_connection(
        (HOST, PORT),
        timeout=5.0,
    )

    request = (
        f"REGISTER|{user_name}|{password}\n"
        .encode()
    )

    sock.sendall(request)

    response = sock.recv(4096).decode()

    assert response.startswith(
        "REGISTER_OK"
    ), f"unexpected register response: {response!r}"

    return sock


def test_drip_feed():
    print("\n[1] Drip feed - one byte per send(), 5ms apart")

    sock = new_connection_and_login(
        "drip_user",
        "pw",
    )

    request = b"NEW|BUY|100|5|1\n"

    try:
        for byte in request:
            sock.send(bytes([byte]))
            time.sleep(0.005)

        response = recv_until(sock, 1)
        ack = parse_ack(response)

        check(
            "single ACK received after byte-by-byte send",
            ack is not None
            and ack["client_order_id"] == "1"
            and ack["status"] == "NEW",
            f"got: {response!r}",
        )
    finally:
        sock.close()


def test_fragmentation_basic():
    print(
        "\n[2] Fragmentation - request split across two writes"
    )

    sock = new_connection_and_login(
        "frag_user",
        "pw",
    )

    request = b"NEW|SELL|200|10|7\n"

    try:
        split_at = 6

        sock.send(request[:split_at])
        time.sleep(0.05)
        sock.send(request[split_at:])

        response = recv_until(sock, 1)
        ack = parse_ack(response)

        check(
            "request reassembled correctly across the split",
            ack is not None
            and ack["client_order_id"] == "7"
            and ack["status"] == "NEW",
            f"got: {response!r}",
        )
    finally:
        sock.close()


def test_fragmentation_newline_isolated():
    print(
        "\n[3] Fragmentation - trailing '\\n' arrives separately"
    )

    sock = new_connection_and_login(
        "frag_nl_user",
        "pw",
    )

    request = b"NEW|BUY|150|3|9\n"

    try:
        sock.send(request[:-1])
        time.sleep(0.05)
        sock.send(request[-1:])

        response = recv_until(sock, 1)
        ack = parse_ack(response)

        check(
            "request completes once the isolated newline arrives",
            ack is not None
            and ack["client_order_id"] == "9"
            and ack["status"] == "NEW",
            f"got: {response!r}",
        )
    finally:
        sock.close()


def test_fragmentation_across_buffer_boundary():
    print(
        "\n[4] Fragmentation - line crosses the 1024-byte "
        "server read buffer"
    )

    sock = new_connection_and_login(
        "frag_big_user",
        "pw",
    )

    # The parser accepts trailing fields after the required NEW fields,
    # allowing the request to be padded beyond the server read-buffer size.
    padding = "|".join(
        f"filler{i}"
        for i in range(200)
    )

    request = (
        f"NEW|SELL|300|1|42|{padding}\n"
        .encode()
    )

    assert len(request) > 1024, (
        "padding did not exceed the server read-buffer size"
    )

    try:
        # Deliberately use irregular chunk sizes so writes do not align
        # with the server's 1024-byte read boundary.
        chunk_sizes = [
            17,
            300,
            1,
            900,
            len(request),
        ]

        position = 0

        for size in chunk_sizes:
            if position >= len(request):
                break

            end = min(
                position + size,
                len(request),
            )

            sock.send(request[position:end])
            position = end
            time.sleep(0.01)

        response = recv_until(sock, 1)
        ack = parse_ack(response)

        check(
            "line reassembled correctly across buffer boundary",
            ack is not None
            and ack["client_order_id"] == "42"
            and ack["status"] == "NEW",
            f"got: {response!r}",
        )
    finally:
        sock.close()


def test_pipelined_requests():
    print(
        "\n[5] Pipelining - 4 requests in one send()"
    )

    sock = new_connection_and_login(
        "pipeline_user",
        "pw",
    )

    try:
        batch = (
            b"NEW|SELL|500|10|1\n"
            b"NEW|BUY|500|10|2\n"
            b"GET_MY_ORDERS\n"
            b"CANCEL|999999\n"
        )

        sock.sendall(batch)

        response = recv_until(sock, 4)
        lines = [
            line
            for line in response.split("\n")
            if line
        ]

        check(
            "received exactly 4 responses for 4 pipelined requests",
            len(lines) == 4,
            f"got {len(lines)} lines: {lines}",
        )

        if len(lines) == 4:
            ack1 = parse_ack(lines[0])

            check(
                "response 1 is ACK for the resting SELL",
                ack1 is not None
                and ack1["client_order_id"] == "1"
                and ack1["status"] == "NEW",
                lines[0],
            )

            ack2 = parse_ack(lines[1])

            check(
                "response 2 is ACK for the crossing BUY (FILLED)",
                ack2 is not None
                and ack2["client_order_id"] == "2"
                and ack2["status"] == "FILLED",
                lines[1],
            )

            check(
                "response 3 is the order list",
                lines[2].startswith("ORDER_LIST|2"),
                lines[2],
            )

            check(
                "response 4 rejects the bogus cancel",
                lines[3].startswith(
                    "REJECT|CANCEL|NOT_FOUND"
                ),
                lines[3],
            )
    finally:
        sock.close()


def test_pipelined_and_drip_combined():
    print(
        "\n[6] Combined - pipelined requests delivered "
        "one byte at a time"
    )

    sock = new_connection_and_login(
        "combo_user",
        "pw",
    )

    try:
        batch = (
            b"NEW|BUY|100|1|1\n"
            b"NEW|BUY|100|1|2\n"
            b"NEW|BUY|100|1|3\n"
        )

        for byte in batch:
            # No delay: exercises many tiny reads without throttling.
            sock.send(bytes([byte]))

        response = recv_until(sock, 3)

        lines = [
            line
            for line in response.split("\n")
            if line
        ]

        check(
            "all 3 requests survived byte-by-byte delivery in order",
            len(lines) == 3
            and all(
                line.startswith("ACK")
                for line in lines
            ),
            f"got: {lines}",
        )

        if len(lines) == 3:
            acks = [
                parse_ack(line)
                for line in lines
            ]

            client_ids = [
                ack["client_order_id"]
                if ack
                else None
                for ack in acks
            ]

            check(
                "client_order_ids came back in send order",
                client_ids == ["1", "2", "3"],
                f"got order: {client_ids}",
            )
    finally:
        sock.close()


def test_half_close_preserves_final_request():
    print(
        "\n[7] Half-close - request arrives before "
        "client shuts down write side"
    )

    sock = new_connection_and_login(
        "halfclose_user",
        "pw",
    )

    try:
        sock.sendall(
            b"NEW|BUY|100|5|77\n"
        )

        # No more writes after this point. The server must still
        # process the complete request already received.
        sock.shutdown(socket.SHUT_WR)

        response = recv_until(sock, 1)
        ack = parse_ack(response)

        check(
            "final request processed after client half-close",
            ack is not None
            and ack["client_order_id"] == "77"
            and ack["status"] == "NEW",
            f"got: {response!r}",
        )
    finally:
        sock.close()


def test_oversized_unterminated_request():
    print(
        "\n[8] Oversized unterminated request"
    )

    sock = socket.create_connection(
        (HOST, PORT),
        timeout=5.0,
    )

    try:
        payload = b"A" * (64 * 1024 + 1)
        sock.sendall(payload)

        sock.settimeout(3)

        try:
            response = sock.recv(4096)

            check(
                "oversized request caused rejection/close",
                response == b""
                or b"REQUEST IS TOO LONG" in response,
                f"got: {response!r}",
            )

        except socket.timeout:
            check(
                "oversized request did not remain open",
                False,
                "server kept oversized connection open",
            )
    finally:
        sock.close()


def test_server_after_oversized_request():
    print(
        "\n[9] Server remains functional after oversized request"
    )

    sock = socket.create_connection(
        (HOST, PORT),
        timeout=5.0,
    )

    try:
        sock.sendall(
            b"REGISTER|after_oversized|pw\n"
        )

        response = recv_until(sock, 1)

        check(
            "server still accepts normal requests",
            response.startswith("REGISTER_OK"),
            f"got: {response!r}",
        )
    finally:
        sock.close()

def test_pending_close_blocks_pipelined_command_after_bad_login():
    print(
        "\n[10] Pending-close - pipelined command after a "
        "failed login must not be processed"
    )

    leaked = False
    last_response = b""

    for _ in range(25):
        sock = socket.create_connection((HOST, PORT), timeout=3.0)

        payload = (
            b"LOGIN|1|definitely-wrong-password\n"
            b"NEW|BUY|100|10|1\n"
        )

        sock.sendall(payload)

        try:
            sock.settimeout(0.3)
            data = sock.recv(4096)
        except socket.timeout:
            data = b""

        last_response = data
        sock.close()

        if b"ACK|" in data:
            leaked = True
            break

    check(
        "no ACK ever leaked after a failed login on the same connection",
        not leaked,
        f"got: {last_response!r}",
    )


def main():
    print(f"Connecting to {HOST}:{PORT}")

    test_drip_feed()
    test_fragmentation_basic()
    test_fragmentation_newline_isolated()
    test_fragmentation_across_buffer_boundary()
    test_pipelined_requests()
    test_pipelined_and_drip_combined()
    test_half_close_preserves_final_request()
    test_oversized_unterminated_request()
    test_server_after_oversized_request()
    test_pending_close_blocks_pipelined_command_after_bad_login()

    print(f"\n{'=' * 50}")
    print(f"{PASSED} passed, {FAILED} failed")
    print(f"{'=' * 50}")

    sys.exit(1 if FAILED else 0)


if __name__ == "__main__":
    main()