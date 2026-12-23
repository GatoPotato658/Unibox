import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


def find_fxc():
    configured = os.environ.get("FXC")
    if configured:
        return configured
    executable = shutil.which("fxc")
    if executable:
        return executable
    root = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)"))
    candidates = sorted((root / "Windows Kits/10/bin").glob("*/x64/fxc.exe"))
    if candidates:
        return str(candidates[-1])
    raise SystemExit("fxc was not found; pass --fxc or set FXC")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--fxc")
    args = parser.parse_args()
    compiler = args.fxc or find_fxc()
    directory = Path(__file__).resolve().parent
    shaders = [
        ("VS_Skinned", "vs_3_0", "VS_Skinned", "VERTEX_SHADER=1"),
        ("PS_Lit", "ps_3_0", "PS_Lit", "PIXEL_SHADER=1"),
    ]
    lines = ["#pragma once", "", "#include <cstdint>", "", "namespace ZelenskyShaders", "{"]
    with tempfile.TemporaryDirectory() as temporary:
        for name, target, entry, define in shaders:
            output = Path(temporary) / f"{name}.cso"
            subprocess.run(
                [compiler, "/nologo", "/O3", "/Ges", "/WX", "/T", target,
                 "/E", entry, "/D", define, "/Fo", str(output),
                 str(directory / "ZelenskyShaders.hlsl")],
                check=True,
            )
            bytecode = output.read_bytes()
            words = struct.unpack(f"<{len(bytecode) // 4}I", bytecode)
            lines += [f"\tinline constexpr std::uint32_t {name}[] =", "\t{"]
            for offset in range(0, len(words), 8):
                lines.append("\t\t" + ", ".join(f"0x{word:08x}" for word in words[offset:offset + 8]) + ",")
            lines += ["\t};", ""]
            print(f"{name}: {len(bytecode)} bytes")
    lines += ["}", ""]
    output_header = directory / "ZelenskyShaders.h"
    output_header.write_text("\n".join(lines), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
