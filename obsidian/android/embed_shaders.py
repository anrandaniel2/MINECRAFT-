#!/usr/bin/env python3
"""Embed the two compiled terrain SPIR-V modules in the Android shared library."""

from __future__ import annotations

import argparse
from pathlib import Path
import struct


def emit(path: Path, name: str, function: str) -> str:
    data = path.read_bytes()
    if len(data) < 20 or len(data) % 4 or struct.unpack_from("<I", data)[0] != 0x07230203:
        raise ValueError(f"{path} is not a complete SPIR-V module")
    lines = []
    for offset in range(0, len(data), 12):
        lines.append("    " + ", ".join(f"0x{byte:02x}" for byte in data[offset : offset + 12]) + ",")
    return f"""const std::vector<std::uint8_t>& {function}() {{
  static const std::vector<std::uint8_t> bytes{{
{chr(10).join(lines)}
  }};
  return bytes;
}}
"""


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--vertex", type=Path, required=True)
    parser.add_argument("--fragment", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = """#include \"obsidian/android/embedded_shaders.hpp\"

namespace obsidian::render {

"""
    source += emit(args.vertex, "terrain.vert", "embedded_terrain_vertex_shader")
    source += "\n"
    source += emit(args.fragment, "terrain.frag", "embedded_terrain_fragment_shader")
    source += "\n}  // namespace obsidian::render\n"
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(source, encoding="utf-8")


if __name__ == "__main__":
    main()
