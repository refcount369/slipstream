#!/usr/bin/env python3
"""Independent check of a slipstream event log.

Recomputes, from scratch and with exact fractions, every number the server
logged, line by line in the server's own processing order (arrival order):

  - each quote's VWAP at x10^8, rounded to nearest, ties to even
  - the feed clock: the largest timestamp seen so far, never moving backwards
  - lazy eviction: entries with ts < now - window are dropped on every event
  - the window's count, its exact sum, and the mean at x10^4 (ties to even)
  - event.late is set on every event on the log shows to be late
  - the L1 book state

With --csv it also checks that the logged quotes and trades for the symbol are
exactly the CSV's rows for that symbol, in file order: nothing lost, nothing
altered on the wire.

Shares no code with the C++ engine. Exit status 0 means every line matched.

usage:
  python3 tools/check_vwap.py --log events.csv --window-ms 30000 [--csv data/QandT.csv]
  python3 tools/check_vwap.py --self-test
"""

import argparse
import csv
import sys
from bisect import insort
from collections import deque
from decimal import Decimal
from fractions import Fraction

PX_SCALE = 10_000          # wire prices
VWAP_SCALE = 100_000_000   # per-quote VWAPs


def round_half_even(x: Fraction) -> int:
    floor = x.numerator // x.denominator
    rest = x - floor
    if rest > Fraction(1, 2):
        return floor + 1
    if rest < Fraction(1, 2):
        return floor
    return floor if floor % 2 == 0 else floor + 1

def bad_price(bid_qty, bid_px, ask_qty, ask_px):
    return (bid_qty > 0 and bid_px <= 0) or (ask_qty > 0 and ask_px <= 0)

def quote_vwap_e8(bid_qty, bid_px, ask_qty, ask_px):
    """Per-quote VWAP at x10^8, or None for an empty quote. Prices are x10^4."""
    qty = bid_qty + ask_qty
    if qty == 0 or bad_price(bid_qty, bid_px, ask_qty, ask_px):
        return None
    exact = Fraction(bid_qty * bid_px + ask_qty * ask_px, qty)  # x10^4
    return round_half_even(exact * (VWAP_SCALE // PX_SCALE))


def mean_px(total_e8, count):
    if count == 0:
        return None
    return round_half_even(Fraction(total_e8, count * (VWAP_SCALE // PX_SCALE)))


def book_state(bid_qty, bid_px, ask_qty, ask_px):
    if bad_price(bid_qty, bid_px, ask_qty, ask_px):
        return "bad_price"
    if bid_qty == 0 or ask_qty == 0:
        return "one_sided"
    if bid_px == ask_px:
        return "locked"
    if bid_px > ask_px:
        return "crossed"
    return "valid"


def opt_int(s):
    return None if s == "" else int(s)


def check_log(log_path, window_ms):
    window_ns = window_ms * 1_000_000
    entries = deque()  # (ts, vwap_e8)
    total = 0
    now = 0
    book = "empty"
    book_ts = 0
    newest = {"md": 0, "oe": 0}     # newest timestamp logged per connection
    errors = []
    lines = 0

    with open(log_path, newline="") as f:
        for row in csv.DictReader(f):
            lines += 1
            seq = row["event.seq"]
            ts = int(row["feed.ts_ns"])
            
            # the server also sees heartbeats and other symbols so it may flag more
            # events as late than the log can prove. It must never flag fewer
            conn = row["net.conn"]
            if ts < newest[conn] and row["event.late"] != "1":
              errors.append(f"seq {seq}: late event not flagged")
            newest[conn] = max(newest[conn], ts)
            now = max(now, ts)  # the clock never moves backwards
            evicted = 0
            while entries and entries[0][0] + window_ns < now:  # ts < now - window
                total -= entries.popleft()[1]
                evicted += 1

            expect = {"clock.now_ns": now, "window.evicted": evicted}
            if row["event.type"] == "quote":
                bq, bp = int(row["quote.bid_qty"]), int(row["quote.bid_px"])
                aq, ap = int(row["quote.ask_qty"]), int(row["quote.ask_px"])
                if ts >= book_ts:             # an older quote never replaces a newer book
                  book, book_ts = book_state(bq, bp, aq, ap), ts
                v = quote_vwap_e8(bq, bp, aq, ap)
                if ts + window_ns < now:      # already older than the window: not added
                  v = None

                if v is not None:
                  insort(entries, (ts, v))    # sorted by time, like the server's window
                  total += v
                expect["quote.vwap_e8"] = v

            expect.update({
                "window.count": len(entries),
                "window.sum_e8": total,
                "vwap.px": mean_px(total, len(entries)),
                "book.state": book,
            })
            for col, want in expect.items():
                got = row[col] if col == "book.state" else opt_int(row[col])
                if got != want:
                    errors.append(f"seq {seq}: {col} logged {got!r}, expected {want!r}")
    return lines, errors


def check_against_csv(log_path, csv_path):
    """Logged quotes/trades for the symbol must equal the CSV rows, in order."""
    with open(log_path, newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        return ["log is empty"]
    symbol = rows[0]["symbol"]

    def px(s):
        return int(Decimal(s) * PX_SCALE)

    def ts(s):
        h, m, rest = s.split(":")
        sec, frac = rest.split(".")
        return ((int(h) * 60 + int(m)) * 60 + int(sec)) * 10**9 + int(frac.ljust(9, "0"))

    want_q, want_t = [], []
    trade_id = 0
    with open(csv_path) as f:
        for line in f:
            if not line[:1].isdigit():
                continue
            c = line.rstrip("\r\n").split(",")
            if c[1] == "T":
                trade_id += 1
            if c[2] != symbol:
                continue
            if c[1] == "Q":
                want_q.append((ts(c[0]), px(c[3]), int(c[4]), px(c[5]), int(c[6])))
            else:
                aggr = c[9] if len(c) > 9 and c[9] else "?"
                want_t.append((ts(c[0]), px(c[7]), int(c[8]), aggr, trade_id))

    got_q = [(int(r["feed.ts_ns"]), int(r["quote.bid_px"]), int(r["quote.bid_qty"]),
              int(r["quote.ask_px"]), int(r["quote.ask_qty"]))
             for r in rows if r["event.type"] == "quote"]
    got_t = [(int(r["feed.ts_ns"]), int(r["trade.px"]), int(r["trade.qty"]),
              r["trade.aggressor"], int(r["trade.id"]))
             for r in rows if r["event.type"] == "trade"]

    errors = []
    for kind, got, want in (("quotes", got_q, want_q), ("trades", got_t, want_t)):
        if got != want:
            errors.append(f"{symbol} {kind}: logged {len(got)}, CSV has {len(want)}"
                          + ("" if len(got) != len(want) else " (same count, values differ)"))
    return errors


def self_test():
    # the worked example: two quotes, $22.22
    q1 = quote_vwap_e8(200, 20 * PX_SCALE, 300, 21 * PX_SCALE)
    q2 = quote_vwap_e8(250, 22 * PX_SCALE, 400, 25 * PX_SCALE)
    assert q1 == 2_060_000_000, q1
    assert q2 == 2_384_615_385, q2
    assert mean_px(q1 + q2, 2) == 222_231  # $22.2231, about $22.22
    assert quote_vwap_e8(0, 100, 0, 101) is None
    assert quote_vwap_e8(0, 100, 50, 101) == 101 * 10_000  # one-sided: that side's price
    assert [round_half_even(Fraction(n, 2)) for n in (1, 3, 5, -1, -3)] == [0, 2, 2, 0, -2]
    print("self-test passed: worked example = $22.2231")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--log")
    ap.add_argument("--window-ms", type=int)
    ap.add_argument("--csv")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()

    if args.self_test:
        self_test()
        return 0
    if not args.log or args.window_ms is None:
        ap.error("--log and --window-ms are required")

    lines, errors = check_log(args.log, args.window_ms)
    if args.csv:
        errors += check_against_csv(args.log, args.csv)
    for e in errors[:20]:
        print(e)
    if errors:
        print(f"FAILED: {len(errors)} mismatches in {lines} events")
        return 1
    print(f"OK: {lines} events, every logged value recomputed and matched"
          + (", inputs match the CSV" if args.csv else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
