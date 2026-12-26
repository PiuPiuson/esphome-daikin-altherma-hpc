# SPDX-License-Identifier: MIT
"""Observe the command callback before a Modbus response, then verify readback."""

import os
import re
import select
import struct
import time

from test_modbus import POLL, frame, run_host


def simulate(master, process):
    words = {
        0: 215,
        1: 415,
        9: 8,
        15: 720,
        201: 0xA511,
        202: 160,
        203: 240,
        210: 500,
        211: 550,
        212: 680,
        231: 225,
        233: 3,
        242: 0,
        247: 0,
    }
    buf = bytearray()
    count = 0

    def request(reg, write=None, *, reject=False, delay=False, drop=False):
        nonlocal count
        while len(buf) < 8:
            assert select.select([master], [], [], 4)[0], (count, reg, process.poll())
            buf.extend(os.read(master, 1024))
        packet = bytes(buf[:8])
        del buf[:8]
        count += 1
        function = 3 if write is None else 6
        expected = frame(
            struct.pack(">BBHH", 1, function, reg, 1 if write is None else write)
        )
        assert packet == expected, (count, packet.hex(), expected.hex())
        if delay:
            time.sleep(0.18)
        if drop:
            return
        if reject:
            response = frame(bytes([1, function | 0x80, 3]))
        elif write is not None:
            words[reg] = write
            if reg == 233:
                words[9] = 4
            response = packet
        else:
            response = frame(struct.pack(">BBBH", 1, 3, 2, words[reg]))
        os.write(master, response)

    def poll():
        for reg in POLL:
            request(reg)

    def limits():
        for reg in [247, 202, 203]:
            request(reg)

    poll()
    limits()
    request(231, 234)
    request(201)
    request(201, 0xA512)
    poll()
    request(233, 5)
    request(242, 0xFFF3)
    request(211)
    request(212)
    request(210, 520)
    request(201)
    request(201, 0xA502)
    poll()
    limits()  # Setpoint too high. No other part of this batch may be written.
    poll()
    request(201)
    request(201, 0xA501, reject=True)
    poll()
    request(247, delay=True)  # A newer setpoint and fan arrive during the read.
    limits()
    request(231, 227)
    request(201)
    request(201, 0xA503)
    words[231] = 225  # The controller accepted the request but rounded it.
    poll()
    request(201, drop=True)  # Unconfirmed panel lock must roll back.
    poll()
    assert not buf and not select.select([master], [], [], 0.4)[0]
    assert process.poll() is None
    print(f"Verified {count} Modbus RTU requests with optimistic controls.")


def main():
    trace = run_host("optimistic.yaml", simulate)
    for expected in (
        "immediate=0 target=23.4 mode=3 fan=9 action=3 lock=1 offset=0.0 rpm=500",
        "immediate=1 target=23.4 mode=2 fan=9 action=3 lock=0 offset=-1.3 rpm=520",
        "immediate=2 target=27.5 mode=0 fan=5 action=2 lock=1 offset=1.2 rpm=510",
        "immediate=3 target=23.4 mode=2 fan=3 action=2 lock=0 offset=-1.3 rpm=520",
        "immediate=4 target=22.2 mode=2 fan=3 action=2 lock=0 offset=-1.3 rpm=520",
        "rapid target=22.7 fan=5",
        "immediate=5 target=22.5 mode=2 fan=5 action=2 lock=1 offset=-1.3 rpm=520",
        "immediate=6 target=22.5 mode=2 fan=5 action=2 lock=0 offset=-1.3 rpm=520",
    ):
        assert expected in trace, expected
    # Two distinct rejected commands must each publish their correction.
    assert (
        trace.count(
            "event target=23.4 mode=2 fan=9 action=2 lock=0 offset=-1.3 rpm=520 warning=1"
        )
        == 2
    )
    assert "event target=23.4 mode=3 fan=9" in trace.split("immediate=0")[0]
    assert "event target=22.2" not in trace.split("rapid target=")[1]
    times = [int(v) for v in re.findall(r"elapsed=(\d+)", trace)]
    assert len(times) == 7 and max(times) < 100, times


if __name__ == "__main__":
    main()
