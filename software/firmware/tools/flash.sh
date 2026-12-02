#!/bin/sh
set -eu

tool_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
usage() {
    echo "usage: $0 [--legacy] [peep.bin] | --factory peep-factory.bin" >&2
    exit 2
}

mode=legacy
case "${1:-}" in
    --factory) [ "$#" -eq 2 ] || usage; mode=factory; shift ;;
    --legacy) shift ;;
    --*) usage ;;
esac
[ "$#" -le 1 ] || usage

if [ "$mode" = legacy ]; then
    image=${1:-"$tool_dir/../build/peep.bin"}
else
    image=$1
fi

command -v dfu-util >/dev/null 2>&1 || {
    echo "dfu-util is required" >&2
    exit 1
}
[ -f "$image" ] || {
    echo "missing firmware: $image" >&2
    exit 1
}

if [ "$mode" = factory ]; then
    python3 "$tool_dir/ota.py" check-factory --image "$image"
else
    python3 - "$image" <<'PY'
import os
import struct
import sys

with open(sys.argv[1], "rb") as image:
    size = os.fstat(image.fileno()).st_size
    vectors = image.read(8)

if len(vectors) != 8 or not 0x1800 < size <= 0x6000:
    sys.exit("Expected a full legacy peep.bin image")

stack, reset = struct.unpack("<II", vectors)
if stack != 0x20001800 or not reset & 1 or not 0x080000C0 <= reset < 0x08001800:
    sys.exit("Expected legacy firmware linked at 0x08000000")
PY
fi

rom_ready() {
    dfu-util -d 0483:df11 -l 2>&1 | grep -qi 'Found DFU: \[0483:df11\]'
}

if ! rom_ready; then
    if [ "$mode" = factory ]; then
        echo "Enter STM32 ROM DFU by bridging BOOT0 to 3.3 V before powering PEEP." >&2
        exit 1
    fi
    dfu-util -d cafe:5045 -a 0 -e
fi

tries=0
while ! rom_ready; do
    tries=$((tries + 1))
    [ "$tries" -lt 50 ] || {
        echo "PEEP did not enter ROM DFU" >&2
        exit 1
    }
    sleep 0.1
done

if [ "$mode" = legacy ]; then
    # dfu-util creates the upload file exclusively.
    marker_dir=$(mktemp -d)
    marker=$marker_dir/marker.bin
    cleanup_marker() {
        rm -f "$marker"
        rmdir "$marker_dir"
    }
    trap cleanup_marker EXIT
    dfu-util -d 0483:df11 -a 0 -s 0x080017d8:8 -U "$marker"
    if [ "$(wc -c < "$marker")" -ne 8 ]; then
        echo "Could not determine the installed PEEP flash layout" >&2
        exit 1
    fi
    if LC_ALL=C grep -qx 'PEEPOTA1' "$marker"; then
        echo "This PEEP contains the OTA loader. Use --factory with a complete factory image." >&2
        exit 1
    fi
    dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D "$image"
else
    dfu-util -d 0483:df11 -a 0 -s 0x08000000 -D "$image"
    echo "Unplug PEEP, remove any BOOT0 bridge while unpowered, and reconnect it."
fi
