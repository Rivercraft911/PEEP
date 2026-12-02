#!/usr/bin/env python3
"""Provision and transmit authenticated PEEP charger firmware."""

from __future__ import annotations

import argparse
import binascii
import hashlib
import hmac
import os
from pathlib import Path
import secrets
import struct
import sys
import zlib


APP_ADDRESS = 0x08001800
FLASH_BASE = 0x08000000
APP_SIZE = 12 * 1024
VECTOR_TABLE_SIZE = 0xC0
IMAGE_MIN_SIZE = VECTOR_TABLE_SIZE + 2
KEY_SIZE = 32
HEADER_SIZE = 48
PAYLOAD_SIZE = 64
FACTORY_SIZE = 32 * 1024
LOADER_SIZE = 6 * 1024
LAYOUT_MARKER = b"PEEPOTA1"
KEY_OFFSET = LOADER_SIZE - KEY_SIZE
APP_METADATA_OFFSET = 30 * 1024
META_COMMIT = 0xB25E
META_SIZE = HEADER_SIZE + 6
SERIAL_MAGIC = b"\xA5\x5A\x49\x52"
ACK = b"\x06"
NAK = b"\x15"


def read_key(path: Path) -> bytes:
    key = path.read_bytes()
    if len(key) != KEY_SIZE or key == b"\xff" * KEY_SIZE:
        raise ValueError("owner key must contain 32 bytes and differ from erased flash")
    return key


def write_new(path: Path, data: bytes, mode: int) -> None:
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
    try:
        with os.fdopen(fd, "wb") as output:
            output.write(data)
    except OSError:
        path.unlink()
        raise


def validate_vectors(image: bytes, address: int, end: int, label: str) -> None:
    stack, reset = struct.unpack_from("<II", image)
    if not 0x200000D0 < stack <= 0x20001800 or stack % 8:
        raise ValueError(f"{label} has an invalid initial stack pointer")
    if not address + VECTOR_TABLE_SIZE + 1 <= reset < end or reset % 2 == 0:
        raise ValueError(f"{label} reset vector must point to Thumb code inside its image")


def validate_image(image: bytes) -> None:
    if not IMAGE_MIN_SIZE <= len(image) <= APP_SIZE:
        raise ValueError(f"application image must be between {IMAGE_MIN_SIZE} and {APP_SIZE} bytes")
    validate_vectors(image, APP_ADDRESS, APP_ADDRESS + len(image), "application")


def package_image(image: bytes, release: int, key: bytes) -> bytes:
    validate_image(image)
    if not 1 <= release <= 0xFFFFFFFF:
        raise ValueError("release must be between 1 and 4294967295")
    prefix = struct.pack("<4sII4s", b"POP1", release, len(image), b"PF42")
    tag = hashlib.blake2s(prefix + image, key=key).digest()
    return prefix + tag + image


def validate_package(package: bytes, key: bytes | None = None) -> int:
    if len(package) < HEADER_SIZE:
        raise ValueError("package header is incomplete")
    magic, release, size, target = struct.unpack_from("<4sII4s", package)
    if magic != b"POP1" or target != b"PF42" or release == 0:
        raise ValueError("package header is invalid")
    image = package[HEADER_SIZE:]
    if len(image) != size:
        raise ValueError("package image length does not match its header")
    validate_image(image)
    if key is not None:
        expected = hashlib.blake2s(package[:16] + image, key=key).digest()
        if not hmac.compare_digest(expected, package[16:HEADER_SIZE]):
            raise ValueError("package authentication failed")
    return release


def validate_loader(loader: bytes) -> None:
    if len(loader) != LOADER_SIZE or loader[KEY_OFFSET - len(LAYOUT_MARKER):KEY_OFFSET] != LAYOUT_MARKER:
        raise ValueError("expected a 6 KiB PEEP OTA loader with the PEEPOTA1 layout marker")
    validate_vectors(loader, FLASH_BASE, FLASH_BASE + KEY_OFFSET - len(LAYOUT_MARKER), "loader")


def factory_image(loader: bytes, image: bytes, release: int, key: bytes) -> bytes:
    validate_loader(loader)
    if loader[KEY_OFFSET:] != b"\xff" * KEY_SIZE:
        raise ValueError("loader key slot must be blank")
    package = package_image(image, release, key)
    factory = bytearray(b"\xff" * FACTORY_SIZE)
    factory[:KEY_OFFSET] = loader[:KEY_OFFSET]
    factory[KEY_OFFSET:LOADER_SIZE] = key
    factory[LOADER_SIZE:LOADER_SIZE + len(image)] = image
    metadata = package[:HEADER_SIZE] + struct.pack("<HI", META_COMMIT, release ^ 0xFFFFFFFF)
    factory[APP_METADATA_OFFSET:APP_METADATA_OFFSET + len(metadata)] = metadata
    return bytes(factory)


def validate_factory(factory: bytes) -> int:
    if len(factory) != FACTORY_SIZE:
        raise ValueError("factory image must be exactly 32 KiB")
    validate_loader(factory[:LOADER_SIZE])
    key = factory[KEY_OFFSET:LOADER_SIZE]
    if key == b"\xff" * KEY_SIZE:
        raise ValueError("factory image must contain a provisioned owner key")

    metadata = factory[APP_METADATA_OFFSET:APP_METADATA_OFFSET + META_SIZE]
    marker, inverse = struct.unpack_from("<HI", metadata, HEADER_SIZE)
    release, size = struct.unpack_from("<II", metadata, 4)
    if marker != META_COMMIT or inverse != (release ^ 0xFFFFFFFF) or not IMAGE_MIN_SIZE <= size <= APP_SIZE:
        raise ValueError("factory image has invalid installed metadata")
    app_end = LOADER_SIZE + size
    unused = factory[app_end:APP_METADATA_OFFSET] + factory[APP_METADATA_OFFSET + META_SIZE:]
    if unused != b"\xff" * len(unused):
        raise ValueError("factory image has data outside the loader, app, and installed metadata")
    return validate_package(metadata[:HEADER_SIZE] + factory[LOADER_SIZE:app_end], key)


def air_record(index: int, discriminator: bytes, payload: bytes) -> bytes:
    body = struct.pack("<H", index) + discriminator + payload.ljust(PAYLOAD_SIZE, b"\xff")
    return body + struct.pack("<I", zlib.crc32(body))


def air_records(package: bytes):
    discriminator = package[16:24]
    yield air_record(0, discriminator, package[:HEADER_SIZE])
    image = package[HEADER_SIZE:]
    for index, offset in enumerate(range(0, len(image), PAYLOAD_SIZE), start=1):
        yield air_record(index, discriminator, image[offset:offset + PAYLOAD_SIZE])


def serial_frame(record: bytes) -> bytes:
    return SERIAL_MAGIC + record + struct.pack("<H", binascii.crc_hqx(record, 0xFFFF))


def transmit(link, package: bytes, passes: int) -> int:
    records = tuple(air_records(package))
    total = len(records)
    for pass_number in range(1, passes + 1):
        print(f"Transmitting pass {pass_number}/{passes} ({total} records).", file=sys.stderr, flush=True)
        for index, record in enumerate(records):
            frame = serial_frame(record)
            if link.write(frame) != len(frame):
                raise OSError(f"short serial write on pass {pass_number}, record {index}")
            reply = link.read(1)
            if reply != ACK:
                response = "rejected" if reply == NAK else "did not acknowledge"
                raise OSError(f"ESP32 {response} pass {pass_number}, record {index}")
            sent = index + 1
            if sent % 24 == 0 or sent == total:
                print(f"ESP32 transmitted {sent}/{total} records on pass {pass_number}/{passes}.",
                      file=sys.stderr, flush=True)
    return total * passes


def send(port: str, package: bytes, passes: int) -> None:
    release = validate_package(package)
    if passes < 1:
        raise ValueError("passes must be positive")
    try:
        import serial
    except ImportError as exc:
        raise ValueError("the send command requires pyserial (python3 -m pip install pyserial)") from exc

    link = serial.Serial(baudrate=115200, timeout=3, write_timeout=3)
    link.port = port
    link.dtr = False
    link.rts = False
    with link:
        link.reset_input_buffer()
        count = transmit(link, package, passes)
    print(f"ESP32 transmitted {count} records for release {release}.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    keygen = commands.add_parser("keygen", help="create a new raw 32-byte owner key")
    keygen.add_argument("--output", type=Path, required=True)

    pack = commands.add_parser("pack", help="authenticate an application and produce an OTA package")
    factory = commands.add_parser("factory", help="create a private 32 KiB wired provisioning image")
    for command in (pack, factory):
        command.add_argument("--app", type=Path, required=True)
        command.add_argument("--release", type=int, required=True)
        command.add_argument("--key", type=Path, required=True)
        command.add_argument("--output", type=Path, required=True)
    factory.add_argument("--loader", type=Path, required=True)
    check_factory = commands.add_parser("check-factory", help="validate a wired provisioning image")
    check_factory.add_argument("--image", type=Path, required=True)

    verify = commands.add_parser("verify", help="verify a package against the owner key")
    verify.add_argument("--key", type=Path, required=True)
    verify.add_argument("--package", type=Path, required=True)

    sender = commands.add_parser("send", help="send a package over the ESP32 maintenance link")
    sender.add_argument("--port", required=True)
    sender.add_argument("--package", type=Path, required=True)
    sender.add_argument("--passes", type=int, default=1)
    args = parser.parse_args()

    try:
        if args.command == "keygen":
            write_new(args.output, secrets.token_bytes(KEY_SIZE), 0o600)
        elif args.command == "pack":
            package = package_image(args.app.read_bytes(), args.release, read_key(args.key))
            write_new(args.output, package, 0o666)
        elif args.command == "factory":
            factory = factory_image(args.loader.read_bytes(), args.app.read_bytes(), args.release, read_key(args.key))
            write_new(args.output, factory, 0o600)
        elif args.command == "check-factory":
            release = validate_factory(args.image.read_bytes())
            print(f"Authenticated factory image for release {release}.")
        elif args.command == "verify":
            release = validate_package(args.package.read_bytes(), read_key(args.key))
            print(f"Authenticated release {release}.")
        elif args.command == "send":
            send(args.port, args.package.read_bytes(), args.passes)
    except (OSError, ValueError) as exc:
        print(f"ota: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
