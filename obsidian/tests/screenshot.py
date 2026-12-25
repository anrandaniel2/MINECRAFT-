#!/usr/bin/env python3
"""Compare native Vulkan screenshots and exercise the real rendered frame, without Pillow."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


def png(path):
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"not PNG: {path}")
    pos, packed, width = 8, bytearray(), 0
    height = depth = color = 0
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        name = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        if name == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", chunk)
            if depth != 8 or color not in (2, 6) or interlace:
                raise ValueError(f"unsupported PNG format: {depth}, {color}, {interlace}")
        elif name == b"IDAT":
            packed.extend(chunk)
        elif name == b"IEND":
            break
        pos += 12 + length
    bpp = 3 if color == 2 else 4
    stride = width * bpp
    raw = zlib.decompress(packed)
    rows = []
    previous = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind = raw[start]
        row = bytearray(raw[start + 1:start + 1 + stride])
        if kind not in range(5):
            raise ValueError(f"invalid PNG filter {kind}")
        for x in range(stride):
            a = row[x - bpp] if x >= bpp else 0
            b = previous[x]
            c = previous[x - bpp] if x >= bpp else 0
            if kind == 1: row[x] = (row[x] + a) & 255
            if kind == 2: row[x] = (row[x] + b) & 255
            if kind == 3: row[x] = (row[x] + (a + b) // 2) & 255
            if kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                predictor = a if pa <= pb and pa <= pc else b if pb <= pc else c
                row[x] = (row[x] + predictor) & 255
        rows.append(row)
        previous = row
    return width, height, bpp, b"".join(rows)


def compare(reference, candidate, tolerance):
    rw, rh, rb, reference = png(reference)
    cw, ch, cb, candidate = png(candidate)
    if (rw, rh, rb) != (cw, ch, cb):
        raise AssertionError(f"different screenshot dimensions: {(rw,rh,rb)} != {(cw,ch,cb)}")
    if rw < 100 or rh < 100:
        raise AssertionError("screenshot is too small")
    pixels = rw * rh
    if len(set(reference[i:i+rb] for i in range(0, len(reference), rb))) < 100:
        raise AssertionError("screenshot has too few distinct colors")
    diff = sum(abs(a-b) for a,b in zip(reference,candidate)) / (pixels*rb)
    if diff > tolerance:
        raise AssertionError(f"mean channel difference {diff:.3f} exceeds {tolerance}")
    return diff


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--binary', required=True)
    parser.add_argument('--output', required=True)
    parser.add_argument('--reference')
    parser.add_argument('--tolerance', type=float, default=1.0)
    parser.add_argument('--width', type=int, default=1280)
    parser.add_argument('--height', type=int, default=720)
    args = parser.parse_args()
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    command = [args.binary, '--screenshot', str(output), '--width', str(args.width), '--height', str(args.height)]
    subprocess.run(command, check=True)
    with tempfile.TemporaryDirectory() as directory:
        second = Path(directory) / 'second.png'
        subprocess.run([args.binary, '--screenshot', str(second), '--width', str(args.width), '--height', str(args.height)], check=True)
        deterministic = compare(output, second, 0.0)
    if args.reference:
        if not Path(args.reference).is_file():
            raise FileNotFoundError(f'missing screenshot baseline: {args.reference}')
        diff = compare(args.reference, output, args.tolerance)
        print(f'Vulkan screenshot: {args.width}x{args.height}, repeat delta {deterministic:.3f}, reference delta {diff:.3f}')
    else:
        print(f'Vulkan screenshot: {args.width}x{args.height}, repeat delta {deterministic:.3f}; no reference baseline supplied')


if __name__ == '__main__':
    main()
