# slipstream

A single-instrument execution engine in C++23. It replays a firm's historical
trades against the market's quotes to answer one question about each trade:
should it have been taken, given the prices at that moment?

**Works today:** the server receives both streams over TCP, merges them into
timestamp order, keeps the best bid and offer and a rolling VWAP, and logs every
event for an independent checker.

**In progress (M3):** accepting or rejecting each trade by price band, maximum
size and participation cap. Dashed lines below are not built yet.

```mermaid
flowchart LR
    CSV[("CSV file<br/>quotes + trades")]
    MD["Market-data client"]
    OE["Order-entry client"]
    OPS["Operator console<br/>HALT / OPEN / CLOSE"]

    subgraph SERVER["Server: C++23, one thread"]
        subgraph NET["Network layer"]
            SOCK["Sockets + epoll loop"]
            FRAME["Stream framing"]
            PARSE["Message parsing"]
            OUT["Outbound messages<br/>SessionControl<br/>planned: NewOrder, Heartbeat"]
        end
        subgraph BIZ["Business layer"]
            MERGE["Timestamp merge"]
            BOOK["L1 order book"]
            VWAP["Rolling VWAP"]
            DEC["Decision engine (planned)<br/>participation, price band, max quantity"]
        end
    end

    CSV --> MD
    CSV --> OE
    MD -- "quotes, one-way TCP" --> SOCK
    OE -- "trades, TCP" --> SOCK
    SOCK --> FRAME --> PARSE --> MERGE
    MERGE -- quotes --> BOOK
    MERGE -- "quotes, trade times" --> VWAP
    MERGE -. trades .-> DEC
    BOOK -.-> DEC
    VWAP -.-> DEC
    DEC -.-> OUT
    OPS --> OUT
    OUT -- "replies, same TCP connection" --> OE
    VWAP --> LOG[("Event log")]
    LOG --> CHK["Python checker"]

    classDef planned stroke-dasharray: 5 5
    class DEC planned
```

## Quick start

The server needs Linux, because it uses `epoll`.

**1. Install the dependencies** (Ubuntu 24.04 or later):

```
sudo apt install git make cmake g++ clang clang-tidy libc++-dev libc++abi-dev libclang-rt-dev python3
```

**2. Build:**

```
cmake --preset release && cmake --build --preset release
```

**3. Start the server.** It waits for both clients:

```
./build/release/slipstream --symbol SYNTH4 --max-quantity 500 --participation-cap 0.15 \
    --vwap-window-ms 30000 --band-bps 25.5 --event-log events.csv
```

**4. In a second terminal, replay the sample file:**

```
./build/release/slipstream_md_client --csv tests/data/small.csv &
./build/release/slipstream_oe_client --csv tests/data/small.csv
```

The server prints its report and exits. It should show 3 quotes, 2 trades and a
final VWAP of 34.1994.

**5. Check the server's log** against an independent calculation:

```
python3 tools/check_vwap.py --log events.csv --window-ms 30000 --csv tests/data/small.csv
```

It should print a line starting with `OK: 5 events`.

## Options

To replay your own file, pass it to both clients and the checker with `--csv`,
and set the server's `--symbol` to one that is in it.

### Server

| Option | Meaning |
|---|---|
| `--symbol SYM` | The one symbol to trade (required) |
| `--max-quantity N` | Largest trade to accept (required, used from M3) |
| `--participation-cap F` | Largest share of volume to take, such as `0.15` (required, used from M3) |
| `--band-bps BPS` | Price band around the VWAP, in basis points (required, used from M3) |
| `--vwap-window-ms MS` | Length of the rolling VWAP window (required) |
| `--event-log FILE` | Write every processed event to a CSV file |
| `--md-host`, `--md-port` | Market-data listener (default `127.0.0.1`, 14200) |
| `--oe-host`, `--oe-port` | Order-entry listener (default `127.0.0.1`, 14300) |
| `--transport tcp` | Only `tcp` is supported today |
| `--drain-ms MS` | At the end of a session, how long to wait for clients to close (default 2000) |

Fractions are parsed straight to fixed point, never through floating point. While
the server runs, type `HALT`, `OPEN` or `CLOSE` to control the session.

### Clients

| Option | Meaning |
|---|---|
| `--csv FILE` | The file to replay (required) |
| `--host`, `--port` | Server address (default `127.0.0.1`, 14200 for MD, 14300 for OE) |
| `--speed N` | Replay N times faster; `0` sends as fast as possible (default 1) |
| `--symbol SYM` | Send only this symbol (default: every row) |
| `--heartbeat-ms MS` | While waiting for the next row, send a heartbeat this often (default 10, `0` = never; none are sent at `--speed 0`) |
| `--drain-ms MS` | After hanging up, how long to wait for the server to close (default 2000) |
| `--connect-retries N` | Connection attempts while the server starts (default 50) |
| `--quiet` | Don't print each message received |

## How it works

This section follows one event through the system, from the CSV file to the log.

### 1. The clients replay the file

Both clients read the whole CSV at startup, connect to the server (retrying
while it starts), and send their rows at the recorded spacing: a row stamped
300 ms after the file's first row goes out 300 ms after the client starts.

- **MD client** sends quotes and doesn't act on anything it receives.
- **OE client** sends trades and prints every `NewOrder`, `Heartbeat`,
  `SessionControl` and `ExecReport` the server sends back. One thread runs
  one `poll()` loop that waits for "server sent something" and "next trade
  is due" at the same time, so neither blocks the other. A `SessionControl`
  CLOSE stops it sending.
- **Teardown:** each client stays connected until the file's last timestamp,
  then half-closes (`shutdown(SHUT_WR)`) and keeps reading until the server
  closes.
- **Heartbeats:** while waiting for its next row, each client sends one every
  10 ms, promising that nothing earlier will follow.
- **Networking details:**
  - `TCP_NODELAY` on every stream, so small frames aren't held back by Nagle's algorithm.
  - `EINTR` retried internally.
  - Writing to a closed peer returns an error instead of raising `SIGPIPE`
    (`MSG_NOSIGNAL` on Linux, `SO_NOSIGPIPE` on macOS).

### 2. The codec turns bytes into messages

TCP delivers a stream of bytes with no message boundaries. `FrameParser` cuts it
back into frames, and `dispatch()` decodes each one and passes it to its handler.

- **One field list per message.** Body size, encode and decode are generated
  from `kFields`, so there is no separate offset table to drift out of sync
  with the struct. A `static_assert` per message checks the derived size
  against the expected wire size.
- **`memcpy` at byte offsets, not packed structs.** Casting a receive buffer to
  a struct pointer is strict-aliasing UB, and packed fields are misaligned.
  A fixed-size `memcpy` compiles to a single load or store.
- **Strict validation at the boundary.** Decode rejects undefined enum values
  and non-canonical symbols, so the engine never sees an impossible state, and
  every message that decodes re-encodes to the same bytes (checked by the
  fuzzer). Integers are not range-checked: a zero quantity is legal wire data,
  and whether it makes sense is the engine's decision.
- **`std::expected` with one-byte error enums.** Malformed input is an
  expected event on a socket, not an exceptional one. No allocation, no
  unwinding, and `[[nodiscard]]` forces every caller to handle the result.
- **Template `dispatch()`.** The handler is called with the concrete message
  type: no `std::variant`, no virtual call, and a handler that doesn't cover
  every type is a compile error.
- **FrameParser:**
  - Fixed 4 KiB buffer.
  - `writable()`/`commit()` let `recv()` write straight into it.
  - The buffer rewinds whenever it drains, so a stream of whole frames never
    needs a `memmove`.
  - The header is validated as soon as its 4 bytes arrive.
  - Errors are sticky, because a TCP stream can't be resynced after a bad
    header.

### 3. The server runs the session

- **One thread, level-triggered epoll** over both listening sockets, both
  client connections and the operator console. The thread sleeps in
  `epoll_wait` until something is ready; nothing spins. Clients may connect in
  either order. (Linux only: epoll. Everything else builds on macOS too.)
- **Non-blocking sockets** with a fixed 64 KiB outgoing buffer per client,
  flushed when epoll reports the socket writable. A client that stops reading
  fills it and is dropped, instead of freezing the loop on a blocking `send()`.
- **Each connection carries only its own message types:** quotes (and
  heartbeats) on MD, trades (and heartbeats) on OE. Anything else, or a malformed
  frame, ends the session: fail closed.
- **Operator console:** `HALT` and `OPEN` are forwarded to the OE client as
  `SessionControl` (the decisions they gate arrive in M3); `CLOSE` sends
  `SessionControl` CLOSE and ends the session.

### 4. Events are put in timestamp order

Quotes and trades arrive on two connections that nothing keeps in step, so the
server merges them by timestamp before processing anything.

- **One slot per stream.** An event waits in its slot until nothing earlier can
  still arrive on the other connection. Heartbeats and other symbols count as
  progress, so a quiet stream doesn't hold up the other one.
- **Quotes go first on a tie.** A trade is judged against every quote up to and
  including its own timestamp.
- **A full slot pauses that socket.** The rest waits in the kernel's buffers, so
  there is no queue and no allocation.
- **The result doesn't depend on arrival order.** The same file gives the same
  log at any replay speed, whichever client starts first. Receive times differ.

"Now" is the largest timestamp processed so far and **never moves backwards**. A
late event is still processed, and counted as a *clock regression* in the report.

### 5. Quotes update the book and the VWAP

The book holds the latest best bid and offer. Each quote replaces it, unless the
quote is older than the one already there. The benchmark each trade will be
judged against is the rolling VWAP:

- **Each quote's VWAP:** (bid size × bid price + ask size × ask price) /
  (bid size + ask size), kept at ×10⁸, four more digits than the ×10⁴ wire
  prices. A one-sided quote reduces to that side's price; a quote with both
  sides empty, or with a price of zero or less, has no VWAP and is skipped.
- **The benchmark is the equal-weight mean of those per-quote values** over the
  window. The tests work through an example by hand ($22.22).
- **One rounding, ties to even.** Each per-quote VWAP is rounded once, to
  nearest with ties to even, so thousands of rounded values summed in the
  window don't drift. The running sum is exact: an entry subtracts exactly the
  value it added. Decisions (M3) compare against sum / count by
  cross-multiplying, so the mean is only divided for display and the log.
- **Fixed ring buffer, 4096 entries,** a power of two so the index wraps with
  a bitmask. No allocation ever. The busiest 30-second window in the sample feed
  holds 32 quotes, so this is 128× headroom.
- **Sorted by timestamp:** a late quote is inserted in time order, walking back
  from the newest entry, so it is evicted on time. An on-time quote costs one
  extra compare.
- **Lazy eviction:** on every event, entries with `ts < now − window` are
  dropped (an entry exactly one window old stays). No timer, no spinning:
  between events nobody reads the VWAP. Trades run eviction too, so a trade
  after a quiet stretch never sees quotes older than one window.
- **Full window: fail closed.** Refusing a quote would leave the VWAP wrong
  until that quote would have aged out, and a wrong benchmark is worse than no
  trade, so overflow ends the session with a non-zero exit.

### 6. Every event is logged

`--event-log FILE` writes one CSV line per processed event, in processing
order. Every number is the exact integer the engine used (prices ×10⁴,
VWAPs ×10⁸, the window sum), so each line can be recomputed and checked.
Column names follow OpenTelemetry's dotted attribute style
(`event.seq`, `window.count`, `vwap.px`, …) so the log could map onto an OTel
exporter later. Lines are formatted into a stack buffer, with no allocation.

### 7. The session ends cleanly

- **Clean end** (both clients have finished, or operator `CLOSE`): one client
  finishing early doesn't end the session. After a `CLOSE`, messages already on
  their way are **still processed** until the clients hang up or the drain
  timeout passes.
- **Error end** (protocol violation, window overflow, slow consumer): stop
  processing at once.
- Either way, queued output is flushed, each connection is half-closed, and the
  server reads until the client closes, so no one sees a reset. Then the
  report prints; the exit status is 0 for a clean end, 1 otherwise.

## Code map

```
slipstream/
├── apps/            the three programs
├── src/
│   ├── clients/     market-data and order-entry clients
│   ├── codec/       bytes to messages and back
│   ├── core/        exact decimals and 128-bit integers
│   ├── engine/      merge, book, VWAP and feed clock
│   ├── net/         TCP sockets and buffers
│   ├── replay/      CSV loading and pacing
│   └── server/      epoll loop, sessions, event log
├── tests/           GoogleTest suites, one folder per src/ folder
│   └── data/        small sample feed
├── fuzz/            libFuzzer target for the frame parser
│   └── corpus/      seed inputs
└── tools/           independent VWAP checker
```

`src/engine/` does no I/O, so it can be tested without sockets. `src/server/`
is the only Linux-only folder.

| File | Role |
|---|---|
| **`apps/`** | |
| `slipstream.cpp`, `md_client.cpp`, `oe_client.cpp` | Read the arguments and call the libraries |
| **`src/clients/`** | |
| `md_client.*` | Sends quotes and heartbeats |
| `oe_client.*` | Sends trades and heartbeats, reads the server's replies |
| `config.*`, `display.*` | Command-line options; console output |
| **`src/codec/`** | |
| `messages.hpp` | Message structs; each lists its fields once, in wire order, in `kFields` |
| `wire.hpp` | Frame header and body sizes, derived from `kFields` and checked at compile time |
| `codec.hpp` | `encode()`, `decode<M>()` and `dispatch()`, generated from `kFields` |
| `frame_parser.*` | Rebuilds frames from a TCP byte stream in a fixed buffer |
| `byte_io.hpp` | Little-endian load and store with `memcpy` |
| `symbol.hpp`, `error.hpp` | 12-character symbol with validation; one-byte error enums |
| **`src/core/`** | |
| `decimal.*`, `int128.hpp` | Exact decimal text to fixed point; 128-bit helpers |
| **`src/engine/`** | |
| `l1_book.hpp` | Latest best bid and offer, and whether it can be trusted |
| `quote_vwap.hpp`, `rounding.hpp` | One quote's VWAP; rounding to nearest, ties to even |
| `vwap_window.hpp` | Rolling window: sorted ring buffer with an exact running sum |
| `feed_clock.hpp` | "Now" in feed time, which never moves backwards |
| `stream_merge.hpp` | Puts quotes and trades into one order by timestamp |
| **`src/net/`** | |
| `tcp.*`, `fd.*` | Listener, stream and connect retry; file descriptors that close themselves |
| `wait.*`, `message_io.hpp` | `poll()` with a deadline; send a message or receive into a parser |
| `out_buffer.hpp` | Fixed-size outgoing buffer for a non-blocking socket |
| `net_error.hpp` | Socket errors as values |
| **`src/replay/`** | |
| `csv.*`, `pacer.hpp` | CSV rows to quotes and trades; when each row is due |
| **`src/server/`** | |
| `server.*`, `event_loop.*` | Connections, session states and operator commands; `epoll` wrapper |
| `event_log.*`, `report.*` | CSV log of every event; end-of-session report |
| `config.*` | Command-line options |
| **`fuzz/`, `tools/`** | |
| `fuzz_frame_parser.cpp`, `make_seeds.py` | Fuzz target; seed generator independent of the C++ codec |
| `check_vwap.py` | Recomputes every logged value, sharing no code with the engine |

## Assumptions and limits

### Assumptions

1. **A message body is exactly the sum of its field widths,** with no padding:
   a Trade is 41 bytes and a NewOrder is 50.
2. **Symbols** are 1–12 printable ASCII characters (`!` to `~`, no spaces),
   NUL-padded. Anything else is rejected as a corrupt frame.
3. **The host is little-endian**, like the wire (x86-64, Apple ARM). Enforced
   by `static_assert`.
4. **Every message type has a fixed body size.** A header whose `body_len`
   doesn't match its type, an unknown type or a wrong version ends the
   connection. There is no resynchronization.
5. **`ts_ns` is nanoseconds since midnight.** The CSV has only a time of day,
   not a date. Timestamps given as plain integers are passed through as nanoseconds.
6. **Trade ids are 1-based file order.** The CSV has no id column, so
   `Trade.id` is the trade's position in the file, and a `NewOrder`'s
   `trade_id` points back at the row that produced it.
7. **Both clients pace from the file's first row** (whatever its type), so
   their schedules line up even though each sends only its own rows. Clients
   started at different moments are skewed by the gap between their starts; the
   merge corrects for that.
8. **Prices have at most 4 decimal places.** A fifth digit is rejected, not
   rounded, since the fixed-point scale can't represent it.
9. **The VWAP is built from quotes only** because the feed has no market trades:
   the trades in it are the firm's own. It is the equal-weight mean of
   per-quote VWAPs. See *Known issues* for what that weighting measures.
10. **Each quote is a full snapshot** of the best bid and offer, so it replaces
    the book unless it is older than the quote already there. A size of 0 on
    one side means that side is empty.
11. **Unusual books are stored, not rejected:** one-sided, locked (bid = ask)
    and crossed (bid > ask) quotes are kept and flagged. M3 acts only on a
    valid book. A side with size but a price of zero or less marks the book
    `bad_price`. That quote is logged but left out of the VWAP.
12. **A late event doesn't end the session.** Late means stamped earlier than
    something already received on the same connection. A late quote counts if it
    is still inside the window and is otherwise dropped; it never replaces a
    newer book. The report counts late quotes, late trades and dropped quotes.

### Known issues

- **Equal-weight VWAP measures update frequency, not volume or time.** A quote
  that rests unchanged for 25 s counts once; twenty updates in one second count
  twenty times. It's the benchmark this project uses, so it's a known limit.
- **A session waits for both clients.** If one freezes or never connects, events
  are held until the operator types `CLOSE`. A silence timeout (M3) fixes this.
- **Logging happens on the hot path** (formatted into a stack buffer, written
  through a 1 MiB stdio buffer). Its cost is measured in M4; moving it to a
  separate thread is planned after that.

### Decided for M3, not built yet

- **Late trades:** judged like any other, and flagged as late.
- **Participation:** counts all trades since the session started.
- **Warm-up:** starts at the symbol's first quote and lasts one window.

## Development builds

The quick start uses the `release` preset. For development, use `debug`, which
also builds and runs the tests:

```
cmake --preset debug
cmake --build --preset debug && ctest --preset debug --timeout 10
```

Every preset needs CMake 3.25+ and Clang with libc++.

| Preset | What it does |
|---|---|
| `debug` | ASan + UBSan, `-Werror`, unit tests |
| `release` | `-O3`, no sanitizers; the only build to use for latency numbers |
| `tidy` | Runs clang-tidy (`.clang-tidy`) on every source as it compiles |
| `fuzz` | Builds the libFuzzer target |

**macOS:** the `debug` preset builds the clients and most tests with Apple's
clang; the server needs Linux. The `tidy` and `fuzz` presets need Homebrew's LLVM
(`brew install llvm`), because Apple's clang has no libFuzzer or clang-tidy.

## Testing

- **Byte-exact layout:** a Quote is compared against hand-written bytes.
  A round-trip test alone can't catch a wrong offset, because encode and
  decode would agree on the mistake.
- **Split frames:** a two-frame stream is split at every byte position, and
  also fed one byte at a time.
- **Error paths:** bad version, unknown type and wrong body length, including
  stickiness and rejection before the body arrives.
- **Network:** loopback tests for half-close, partial writes (a 4 MiB
  `send_all`), writing to a closed peer (the test would die on `SIGPIPE`),
  connect retry while a server starts, refused and unresolvable hosts.
- **CSV:** exact price conversion (`0.3` is `3000`, never `2999`), both
  timestamp formats, every malformed-row case.
- **Engine:** rounding ties, a worked VWAP example quote by quote, the
  eviction boundary, a full window refusing entries, late quotes leaving on
  time, an older quote not replacing the book, and two 20,000-step churn tests
  that check the running sum against a fresh recomputation every step.
- **Server:** the test plays both clients over loopback. It covers a worked
  VWAP example over the wire, symbol filtering, empty quotes, eviction triggered by
  a trade, processing in timestamp order, late events, bad prices, wrong message
  types and malformed frames ending the session, window overflow, clients connecting
  in either order, HALT/CLOSE from the console, the exact event log contents, and a
  regression test for messages in flight when the other client leaves. The merge is
  also tested alone: 500 random arrival orders must all give the same output.
- **Reference checker:** `tools/check_vwap.py` recomputes every logged value
  with exact fractions, sharing no code with the engine, and checks the logged
  inputs against the CSV. The full 10,000-event feed, replayed through the real
  binaries for all five symbols (a 5 s window, thousands of
  evictions), matched on every line. Tampering a single window sum by 10⁻⁸ of
  a dollar, or dropping one event, makes it fail.
- **Clients end to end:** the test plays the server over loopback. It checks
  quotes arrive in order with the right fields, rows arrive no earlier than
  their recorded spacing, NewOrder replies are counted, SessionControl CLOSE
  stops sending, heartbeats fill quiet stretches, and the OE client stays
  connected until the file ends.
- **Fuzzing:** random input in random-sized chunks. Every message that decodes
  must re-encode to identical bytes. Seeds come from an independent Python
  encoder:

```
python3 fuzz/make_seeds.py
cmake --preset fuzz && cmake --build --preset fuzz
./build/fuzz/fuzz_frame_parser build/corpus fuzz/corpus -max_total_time=60
```

The first directory collects new inputs the fuzzer finds; the second holds the
committed seeds and is only read.

## Roadmap

| Milestone | Scope | Status |
|---|---|---|
| M1 | Codec, frame parser, CSV replay clients (MD and OE) | Done |
| M2 | Server, L1 book, rolling VWAP (O(1) amortized ring buffer) | Done |
| M3 | Timestamp merge, warm-up, price band, max quantity, participation cap | In progress |
| M4 | Latency measurement, logging thread, UDP multicast with sequence numbers | Planned |
