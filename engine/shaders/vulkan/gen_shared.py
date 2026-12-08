#!/usr/bin/env python3
"""Generates ShaderShared.glsl from ../ShaderShared.h, the structures C++ and the shaders share.

The C++ header is the one source of truth for the layouts (Metal includes it directly). GLSL has
no enums or `unsigned int` and spells the vector types differently, so this rewrites:
  - the Metal/C++ type prelude (#ifdef __METAL_VERSION__ ... #endif) -> nothing
  - sc_float4x4 / sc_float4 -> mat4 / vec4, unsigned int -> uint
  - enum Name { a = 0, b = 1 }; -> const uint a = 0u; const uint b = 1u;
  - #pragma once -> an include guard
Buffers declare these structs with std430, whose rules match the C++ layout (vec4 and mat4
16-byte aligned, as alignas(16) makes them in C++; float arrays tightly packed).

usage: gen_shared.py <ShaderShared.h> <ShaderShared.glsl>
"""
import re
import sys


def convert(src: str) -> str:
    # The type prelude: the first #ifdef __METAL_VERSION__ block, through its #endif.
    src = re.sub(r"#ifdef __METAL_VERSION__.*?#endif\n", "", src, count=1, flags=re.S)
    src = src.replace("#pragma once", "#ifndef SC_SHADER_SHARED_GLSL\n#define SC_SHADER_SHARED_GLSL", 1)

    def enum(m: re.Match) -> str:
        body = re.sub(r"//[^\n]*", "", m.group(1))
        out, value = [], -1
        for item in body.split(","):
            item = item.strip()
            if not item:
                continue
            name, _, expr = item.partition("=")
            value = int(expr.strip(), 0) if expr.strip() else value + 1
            out.append(f"const uint {name.strip()} = {value}u;")
        return "\n".join(out)

    src = re.sub(r"enum\s+\w+\s*\{(.*?)\};", enum, src, flags=re.S)
    src = re.sub(r"\bunsigned int\b", "uint", src)
    src = re.sub(r"\bsc_float4x4\b", "mat4", src)
    src = re.sub(r"\bsc_float4\b", "vec4", src)
    return "// Generated from ShaderShared.h by gen_shared.py: do not edit.\n" + src + "\n#endif\n"


def main() -> None:
    src_path, out_path = sys.argv[1], sys.argv[2]
    with open(src_path, encoding="utf-8") as f:
        text = convert(f.read())
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(text)


if __name__ == "__main__":
    main()
