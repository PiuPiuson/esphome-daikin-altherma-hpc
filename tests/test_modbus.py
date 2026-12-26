# SPDX-License-Identifier: MIT
"""Run the real ESPHome host component against a simulated Modbus RTU peer."""

import os
import pty
import select
import struct
import subprocess
import tempfile
import time
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
POLL = [0, 1, 9, 15, 210, 242, 231, 201, 233]


def frame(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    return data + struct.pack("<H", crc)


def simulate(master, process):
    # Reserved bits in 201 must survive every change, including the panel lock.
    words = {
        0: 215,
        1: 415,
        9: 8,
        15: 720,
        202: 160,
        203: 240,
        211: 550,
        212: 680,
        245: 200,
        246: 250,
        247: 0,
        210: 500,
        242: 0,
        231: 225,
        201: 0xA511,
        233: 3,
    }
    reads = [(3, r, 1) for r in POLL]
    config = (3, 201, 1)
    limits = [(3, 247, 1), (3, 202, 1), (3, 203, 1)]
    rpm_limits = [(3, 211, 1), (3, 212, 1)]
    commands = [
        limits + [(6, 231, 234)],  # No fan or selector write on a setpoint change.
        [config, (6, 201, 0xA512)],
        [config, (6, 201, 0xA502)],
        [config, (6, 201, 0xA582)],
        [(6, 233, 3), config, (6, 201, 0xA502)],
        [(6, 242, 0xFFF3)],
        rpm_limits + [(6, 210, 520)],
        [config, (6, 201, 0xA582)],
    ]
    expected = reads.copy()
    for change in commands:
        expected.extend(change + reads)
    reject = len(expected)
    expected += [(6, 233, 5)] + reads  # Refuse the selector and keep standby.
    expected += limits + reads  # Setpoint exceeds the configured upper limit.
    expected += rpm_limits + reads  # Minimum would exceed the night maximum.
    timeout = len(expected)
    expected += [config] + reads  # A missed read must never trigger a blind write.
    overlap = len(expected) + 1
    expected += [(6, 233, 3), config] + reads  # OFF supersedes an in-flight wake.
    restricted = len(expected)
    expected += [(3, 247, 1), (3, 245, 1), (3, 246, 1), (6, 231, 245)] + reads
    expected += [(6, 233, 5), config, (6, 201, 0xA513)] + reads
    bad_selector = len(expected) - 1
    expected += reads[:-1]  # Reserved fan program, followed by another recovery poll.
    bad_program = len(expected) - 1
    expected += reads

    buf = bytearray()
    for index, request in enumerate(expected):
        while len(buf) < 8:
            if not select.select([master], [], [], 3)[0]:
                raise AssertionError(
                    f"Timeout at request {index}: {request}, exit={process.poll()}"
                )
            buf.extend(os.read(master, 1024))
        packet = bytes(buf[:8])
        del buf[:8]
        assert packet == frame(packet[:6]), packet.hex()
        unit, function, reg, value = struct.unpack(">BBHH", packet[:6])
        assert unit == 1 and (function, reg, value) == request, (
            index,
            request,
            packet.hex(),
        )
        if index == timeout:
            continue
        if index == overlap:
            time.sleep(0.18)
        if index == restricted:
            words[247] = 1 << 5
        if function == 3:
            word = {bad_selector: 17, bad_program: 0xA517}.get(index, words[reg])
            response = frame(struct.pack(">BBBH", unit, function, 2, word))
        elif index == reject:
            response = frame(bytes([unit, function | 0x80, 3]))
        else:
            words[reg] = value
            if reg == 233:
                words[9] = 4 if value == 5 else 8
            response = packet
        os.write(master, response)

    # The final invalid temperature must not partially change the season.
    assert not buf and not select.select([master], [], [], 0.7)[0], (
        "Unexpected command after failure"
    )
    assert process.poll() is None, "Host exited unexpectedly"
    print(
        f"Verified {len(expected)} Modbus RTU requests, including a rejected mode change."
    )


def main():
    port = Path("/tmp") / f"hpc-{uuid.uuid4().hex}"
    master, slave = pty.openpty()
    try:
        port.symlink_to(os.ttyname(slave))
        with tempfile.TemporaryDirectory() as work:
            env = dict(
                os.environ,
                ESPHOME_PREFDIR=work,
                ESPHOME_BUILD_PATH=work,
                ESPHOME_DATA_DIR=work,
            )
            subprocess.run(
                [
                    "esphome",
                    "-s",
                    "test_port",
                    str(port),
                    "compile",
                    str(HERE / "host.yaml"),
                ],
                env=env,
                check=True,
            )
            binary = Path(work) / "hpc-host/.pioenvs/hpc-host/program"
            with tempfile.TemporaryFile() as logs:
                process = subprocess.Popen(
                    [binary], env=env, stdout=logs, stderr=logs, cwd=work
                )
                try:
                    simulate(master, process)
                finally:
                    process.terminate()
                    process.wait(timeout=5)
                    logs.seek(0)
                    trace = logs.read().decode(errors="replace")
                    print(trace)
                assert (
                    "step=1 room=21.5 target=23.4 mode=3 fan=3 action=3 lock=1" in trace
                )
                assert (
                    "step=4 room=21.5 target=23.4 mode=0 fan=9 action=0 lock=0" in trace
                )
                assert (
                    "step=7 room=21.5 target=23.4 mode=3 fan=9 action=3 lock=0 offset=-1.3 rpm=520"
                    in trace
                )
                assert "Modbus request failed for register 233" in trace
                assert "Modbus request failed for register 201" in trace
                assert (
                    "step=15 room=21.5 target=24.5 mode=2 fan=5 action=2 lock=1"
                    in trace
                )
                assert trace.count("Unexpected controller mode word") == 2
                assert "Blocked register 231 write" in trace
                assert "Blocked register 210 write" in trace
                assert "step=16" not in trace
    finally:
        port.unlink(missing_ok=True)
        os.close(slave)
        os.close(master)


if __name__ == "__main__":
    main()
