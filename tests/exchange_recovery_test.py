"""Kills the order book server while orders are arriving, then checks what it recovers.

The expected book is worked out here, by a separate and simple version of the matching rules, from
the same orders. The recovered snapshot must equal it byte for byte.

    python3 tests/exchange_recovery_test.py SERVER WORK_DIRECTORY
"""

import pathlib
import random
import signal
import socket
import struct
import subprocess
import sys

COMMAND = struct.Struct("<BBBBIQqII")
EVENT = struct.Struct("<BBHIQQqII")
RESTING = struct.Struct("<qQIB")
NEW, CANCEL, BUY, SELL, GTC, IOC, DONE = 1, 2, 1, 2, 0, 1, 5
HEADER, RECORD = 8, 48


def orders(count, seed):
    rng = random.Random(seed)
    result, next_id = [], 1
    for tag in range(count):
        if rng.random() < 0.3 and next_id > 1:
            result.append((CANCEL, 0, GTC, tag, rng.randrange(1, next_id), 0, 0))
        else:
            side = rng.choice((BUY, SELL))
            tif = IOC if rng.random() < 0.1 else GTC
            price = 1000 + rng.randint(-8, 8)
            result.append((NEW, side, tif, tag, next_id, price, rng.randint(1, 50)))
            next_id += 1
    return result


def expected_snapshot(commands):
    book = {}  # id -> [side, price, remaining], in order of arrival
    for kind, side, tif, _, order_id, price, quantity in commands:
        if kind == CANCEL:
            book.pop(order_id, None)
            continue
        sign = 1 if side == BUY else -1
        crossing = [
            (sign * other[1], arrival, key)
            for arrival, (key, other) in enumerate(book.items())
            if other[0] != side and sign * other[1] <= sign * price
        ]
        for _, _, key in sorted(crossing):
            filled = min(quantity, book[key][2])
            quantity -= filled
            book[key][2] -= filled
            if book[key][2] == 0:
                del book[key]
            if quantity == 0:
                break
        if quantity and tif == GTC:
            book[order_id] = [side, price, quantity]
    resting = sorted(book.items(), key=lambda item: item[1][1])  # Stable: arrival order stays.
    return b"".join(RESTING.pack(o[1], key, o[2], o[0]) for key, o in resting)


def start(server, journal, snapshot):
    process = subprocess.Popen(
        [server, "--journal", str(journal), "--snapshot", str(snapshot)],
        stdout=subprocess.PIPE,
        text=True,
    )
    line = process.stdout.readline()
    assert line.startswith("listening on port "), line
    return process, int(line.split()[-1])


def send_until(port, commands, stop_after):
    """Sends the commands and returns once `stop_after` of them have been answered."""
    client = socket.create_connection(("127.0.0.1", port), timeout=20)
    client.sendall(b"".join(COMMAND.pack(c[0], c[1], c[2], 0, c[3], c[4], c[5], c[6], 0)
                            for c in commands))
    data, done = b"", 0
    while done < stop_after:
        chunk = client.recv(65536)
        assert chunk, "the server closed the connection"
        data += chunk
        whole = len(data) // EVENT.size * EVENT.size
        done += sum(1 for event in EVENT.iter_unpack(data[:whole]) if event[0] == DONE)
        data = data[whole:]
    return client, done


def replay(server, journal, snapshot):
    output = subprocess.run(
        [server, "--journal", str(journal), "--replay-only", "--snapshot", str(snapshot)],
        check=True, capture_output=True, text=True,
    ).stdout
    return int(output.split()[1]), snapshot.read_bytes()


def main(server, work):
    work = pathlib.Path(work)
    work.mkdir(parents=True, exist_ok=True)
    journal, snapshot = work / "orders.wal", work / "book.bin"
    commands = orders(20000, 11)
    for trial, stop_after in enumerate((1, 500, 7000)):
        journal.unlink(missing_ok=True)
        process, port = start(server, journal, snapshot)
        try:
            client, answered = send_until(port, commands, stop_after)
        finally:
            process.send_signal(signal.SIGKILL)
            process.wait()
        client.close()

        stored, recovered = replay(server, journal, snapshot)
        assert stored >= answered, f"answered {answered} orders but only {stored} were stored"
        assert recovered == expected_snapshot(commands[:stored]), f"trial {trial}: books differ"
        assert replay(server, journal, snapshot) == (stored, recovered)

        # A record that was cut off half way is dropped, and the server carries on from there.
        with open(journal, "ab") as file:
            file.write(b"\x01" * (RECORD // 2))
        process, port = start(server, journal, snapshot)
        more = commands[stored:stored + 300]
        client, _ = send_until(port, more, len(more))
        process.send_signal(signal.SIGTERM)
        assert process.wait(timeout=20) == 0
        client.close()
        total = stored + len(more)
        assert journal.stat().st_size == HEADER + total * RECORD
        assert snapshot.read_bytes() == expected_snapshot(commands[:total])
        print(f"killed after {answered} replies: {stored} stored, book of "
              f"{len(recovered) // RESTING.size} orders matches")


if __name__ == "__main__":
    main(*sys.argv[1:])
