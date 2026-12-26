# SPDX-License-Identifier: MIT
"""Verify extended diagnostics and actual FC03/FC06 traffic on an ESPHome host."""

import os
import select
import struct

from test_modbus import POLL, frame, run_host

SLOW = [
    221,
    222,
    218,
    219,
    211,
    212,
    213,
    214,
    230,
    234,
    215,
    209,
    243,
    244,
    247,
    202,
    203,
    245,
    246,
]


def simulate(master, process):
    words = {
        0: 215,
        1: 415,
        8: 227,
        9: 9,
        15: 720,
        104: 0x312,
        105: 0x0492,
        201: 1,
        202: 160,
        203: 280,
        209: 0,
        210: 500,
        211: 550,
        212: 680,
        213: 1100,
        214: 1500,
        215: 1700,
        218: 300,
        219: 200,
        221: 500,
        222: 420,
        230: 780,
        231: 225,
        233: 3,
        234: 1220,
        242: 0,
        243: 0,
        244: 0,
        245: 200,
        246: 240,
        247: 32,
    }
    buf = bytearray()
    count = 0
    slow_index = 0

    def request(reg, write=None, error=None):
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
        if error == "timeout":
            return
        if error == "missing":
            response = frame(bytes([1, function | 0x80, 2]))
        elif write is not None:
            # One controller silently rounds a threshold despite a valid echo.
            words[reg] = 320 if reg == 218 else write
            response = packet
        else:
            response = frame(struct.pack(">BBBH", 1, 3, 2, words[reg]))
        os.write(master, response)

    def poll():
        for reg in POLL:
            request(reg)

    def extras(cycle):
        nonlocal slow_index
        request(8)
        request(104)
        if cycle > 0:
            words[105] = 0
        request(105, error="timeout" if cycle == 1 else None)
        for _ in range(4):
            reg = SLOW[slow_index % len(SLOW)]
            if reg == 221 and cycle >= 4:
                words[221] = 0 if cycle < 9 else 420
            request(reg, error="missing" if reg == 244 and cycle == 3 else None)
            slow_index += 1

    def change(reg, raw, *bounds):
        for other in bounds:
            request(other)
        request(reg, write=raw)
        request(reg)

    # Five complete, read-only polls cover the entire map despite a timeout and
    # an unsupported probe. No setting may write at startup or on a failed read.
    for cycle in range(5):
        poll()
        extras(cycle)
    poll()
    change(211, 570, 210, 213, 234)
    change(212, 730, 210, 214)
    change(213, 1150, 211)
    change(214, 1490, 212, 215)
    change(230, 800, 210, 215)
    change(234, 1250, 211)
    change(215, 1600, 214, 230)
    change(218, 325)
    change(219, 195)
    change(243, 0xFFF3)
    change(209, 15)
    poll()
    request(210)
    request(213)  # 1200 would exceed Auto maximum. No FC06 is allowed.
    poll()
    request(211)
    request(212)
    request(230, error="missing")  # Failed preflight must cancel the write.
    poll()
    request(211)
    request(212)
    request(230)
    request(210, write=520)
    for cycle in range(5, 9):
        poll()
        extras(cycle)
    poll()
    change(244, 7)  # An H4 reply has now established support.
    poll()
    words[104] = 0x65
    words[9] = 6
    extras(9)
    poll()
    request(244, write=0xFFFE)
    request(244, error="timeout")
    # Lost verification cancels the queued presence change. A second H4
    # command must stay blocked until a fresh valid reading is acquired.
    poll()
    extras(10)
    assert process.poll() is None
    print(
        f"Verified {count} extended Modbus RTU requests across {len(words)} registers."
    )


def main():
    trace = run_host("extended.yaml", simulate)
    for expected in (
        "target=22.7 valves=10 heat=1 cool=0 stop=1 frost=1 code=1170 alarm=1 motor=1 probe=1 filter=1",
        "status=Heating, H2 fan stop, Frost protection, Alarm faults=Air probe, H2 probe, Fan motor, Clean filter",
        "service=Clean filter hours=420 interval=500 remaining=80 known=1",
        "service=Unavailable hours=420 interval=500 remaining=80 known=0",
        "service=OK hours=420 interval=500 remaining=80 known=1",
        "service=Timer disabled hours=420 interval=0",
        "faults=Unavailable",
        "faults=None",
        "local=16.0-28.0 web=20.0-24.0 restricted=1 h4_valid=0",
        "Blocked register 244 write",
        "Blocked register 211 write against register 213",
        "Modbus request failed for register 230",
        "Controller returned a different value for register 218",
        "preview=570/730/1150/1490/800/1250/1600 heat=32.5 cool=19.5 h2=-1.3 saving=1.5",
        "heat=32.0 cool=19.5 h2=-1.3 saving=1.5",
        "quiet_reverted=570",
        "h4_preview=0.7",
        "h4=0.7 minimum=520",
        "cycle=14 room=21.5",
        "service=Service due hours=420 interval=420 remaining=0 known=1",
        "status=Cooling, H4 fan stop, Water trend stop, unknown flag",
        "valves=01 heat=0 cool=1 stop=1 frost=0",
        "h4_after_timeout=0 saving=1.5",
    ):
        assert expected in trace, expected


if __name__ == "__main__":
    main()
