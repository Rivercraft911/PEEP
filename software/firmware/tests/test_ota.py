"""Build Python-oracle OTA fixtures and test the host tooling."""

from contextlib import redirect_stderr
import hashlib
import importlib.util
from io import StringIO
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import zlib


TOOL = Path(__file__).resolve().parent.parent / "tools" / "ota.py"
spec = importlib.util.spec_from_file_location("peep_ota", TOOL)
ota = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ota)
TEST_KEY = bytes(range(32))


def app(length, pattern):
    return struct.pack("<II", 0x20001800, 0x080018C1) + bytes(
        (i * pattern + pattern) & 0xFF for i in range(length - 8)
    )


def package(image, release, key=TEST_KEY):
    fields = struct.pack("<4sII4s", b"POP1", release, len(image), b"PF42")
    return fields + hashlib.blake2s(fields + image, key=key).digest() + image


def air_data(signed):
    image = signed[48:]
    payloads = [signed[:48]] + [image[i:i + 64] for i in range(0, len(image), 64)]
    records = []
    for index, payload in enumerate(payloads):
        body = struct.pack("<H8s", index, signed[16:24]) + payload + b"\xff" * (64 - len(payload))
        records.append(body + struct.pack("<I", zlib.crc32(body)))
    return records


def write_fixtures(path):
    signed_images = [
        package(app(4495, 11), 3),
        package(app(12288, 17), 4),
        package(app(1147, 23), 5),
        package(struct.pack("<I", 0x200000D0) + app(257, 29)[4:], 6),
        package(app(257, 31), 7, bytes(reversed(TEST_KEY))),
    ]
    with path.open("wb") as fixture:
        for signed in signed_images:
            fixture.write(struct.pack("<I", len(signed) - 48))
            fixture.write(signed)
            fixture.writelines(air_data(signed))
        data = bytes((i * 37 + 1) & 0xFF for i in range(12288))
        for length in (0, 8, 47, 48, 49, 111, 112, 113, 1023, 1024, 1025, 12287, 12288):
            fixture.write(struct.pack("<H", length))
            fixture.write(hashlib.blake2s(bytes(range(16)) + data[:length], key=TEST_KEY).digest())


def command(*args, succeeds=True):
    completed = subprocess.run([sys.executable, "-B", str(TOOL), *map(str, args)],
                               capture_output=True, text=True)
    assert (completed.returncode == 0) == succeeds, completed.stderr
    return completed


def test_commands(directory):
    generated_key = directory / "generated-key"
    command("keygen", "--output", generated_key)
    assert len(generated_key.read_bytes()) == 32
    assert stat.S_IMODE(generated_key.stat().st_mode) == 0o600
    command("keygen", "--output", generated_key, succeeds=False)

    image = app(1933, 7)
    key_file = directory / "fixture-key"
    key_file.write_bytes(TEST_KEY)
    app_file = directory / "app.bin"
    app_file.write_bytes(image)
    release_args = ["--app", app_file, "--release", "9", "--key", key_file]
    packed = directory / "app.pop"
    command("pack", *release_args, "--output", packed)
    assert packed.read_bytes() == package(image, 9)
    command("verify", "--package", packed, "--key", key_file)
    corrupted = bytearray(packed.read_bytes())
    corrupted[-1] ^= 1
    packed.write_bytes(corrupted)
    command("verify", "--package", packed, "--key", key_file, succeeds=False)

    loader_file = directory / "loader.bin"
    loader = bytearray(b"\xff" * 6144)
    loader[:8] = struct.pack("<II", 0x20001800, 0x080000C1)
    loader[0x17D8:0x17E0] = b"PEEPOTA1"
    loader_file.write_bytes(loader)
    factory = directory / "factory.bin"
    command("factory", *release_args, "--loader", loader_file, "--output", factory)
    assert stat.S_IMODE(factory.stat().st_mode) == 0o600
    combined = factory.read_bytes()
    assert len(combined) == 32768
    assert combined[:0x17E0] == loader[:0x17E0]
    assert combined[0x17E0:6144] == TEST_KEY
    assert combined[6144:6144 + len(image)] == image
    assert combined[0x7800:0x7836] == package(image, 9)[:48] + struct.pack("<HI", 0xB25E, ~9 & 0xFFFFFFFF)
    command("check-factory", "--image", factory)
    for damaged_offset in (0, 0x17D8, 0x17E0, 6144 + 32, 0x4800, 0x7832):
        damaged = bytearray(combined)
        damaged[damaged_offset] ^= 1
        factory.write_bytes(damaged)
        command("check-factory", "--image", factory, succeeds=False)


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ (0x1021 if crc & 0x8000 else 0)) & 0xFFFF
    return crc


def test_serial():
    class Serial:
        def __init__(self, fail_on=None, reply=b"\x15"):
            self.writes = []
            self.reply = reply
            self.fail_on = fail_on
            self.awaiting_ack = False

        def write(self, data):
            assert not self.awaiting_ack
            self.writes.append(data)
            self.awaiting_ack = True
            return len(data)

        def read(self, length):
            assert self.awaiting_ack and length == 1
            self.awaiting_ack = False
            return self.reply if len(self.writes) == self.fail_on else b"\x06"

    signed = package(app(3136, 17), 10)
    expected = [b"\xa5\x5a\x49\x52" + record + struct.pack("<H", crc16(record))
                for record in air_data(signed)]
    connection = Serial()
    with redirect_stderr(StringIO()) as progress:
        assert ota.transmit(connection, signed, 2) == 2 * len(expected)
    assert connection.writes == expected * 2
    assert progress.getvalue().splitlines() == [
        "Transmitting pass 1/2 (50 records).",
        "ESP32 transmitted 24/50 records on pass 1/2.",
        "ESP32 transmitted 48/50 records on pass 1/2.",
        "ESP32 transmitted 50/50 records on pass 1/2.",
        "Transmitting pass 2/2 (50 records).",
        "ESP32 transmitted 24/50 records on pass 2/2.",
        "ESP32 transmitted 48/50 records on pass 2/2.",
        "ESP32 transmitted 50/50 records on pass 2/2.",
    ]
    for failed_reply in (b"", b"\x15"):
        connection = Serial(fail_on=24, reply=failed_reply)
        with redirect_stderr(StringIO()) as progress:
            try:
                ota.transmit(connection, signed, 2)
            except OSError:
                assert connection.writes == expected[:24]
            else:
                raise AssertionError("transmission proceeded without an ACK")
        assert progress.getvalue().splitlines() == ["Transmitting pass 1/2 (50 records)."]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        fixture = directory / "fixture.bin"
        write_fixtures(fixture)
        subprocess.run([sys.argv[1], str(fixture)], check=True)
        test_commands(directory)
        test_serial()
