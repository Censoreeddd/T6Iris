#!/usr/bin/env python3
"""Turns the weather shader (the pieces of core/src/Graphics/WeatherShader.hpp) into C++ the preview compiles: the
shader's text as HLSL, then renamed and cut where C++ and HLSL part (see hlsl_emu.hpp for what the C++ has).
usage: translate.py weather.hlsl|WeatherShader.hpp out.inc [--hlsl out.hlsl]"""
import re, sys


def pieces_of(header_text):
    out = []
    i = header_text.index('PIECES[]')
    while True:
        j = header_text.find('R"(', i)
        if j < 0:
            break
        k = header_text.index(')"', j + 3)
        out.append(header_text[j + 3:k])
        i = k + 2
        # stop at the closing of the array
        tail = header_text[i:i + 20].lstrip(', \r\n')
        if tail.startswith('}'):
            break
    return ''.join(out)


def matching_brace(text, open_index):
    depth = 0
    for i in range(open_index, len(text)):
        if text[i] == '{':
            depth += 1
        elif text[i] == '}':
            depth -= 1
            if depth == 0:
                return i
    raise SystemExit('unbalanced braces')


INTRINSICS = ['lerp', 'saturate', 'frac', 'smoothstep', 'step', 'min', 'max', 'clamp', 'abs', 'floor', 'ceil', 'sqrt',
              'rsqrt', 'exp', 'exp2', 'log', 'log2', 'pow', 'sin', 'cos', 'tan', 'atan', 'atan2', 'asin', 'acos', 'dot',
              'cross', 'length', 'distance', 'normalize', 'reflect', 'refract', 'sign', 'fmod', 'round', 'any', 'mad',
              'rcp', 'isnan']


def cbuffer_members(hlsl):
    """[(type, components, name, array count or 0)] of the cbuffer, in order"""
    s = re.sub(r'//[^\n]*', '', hlsl)
    m = re.search(r'cbuffer\s+\w+\s*:\s*register\(\w+\)\s*\{', s)
    body = s[m.end():matching_brace(s, m.end() - 1)]
    out = []
    for d in re.finditer(r'\b(float|int|uint)([234]?)\s+(\w+)\s*(?:\[(\d+)\])?\s*;', body):
        out.append((d.group(1), int(d.group(2) or 1), d.group(3), int(d.group(4) or 0)))
    return out


def loader_of(members):
    """C++ that reads the constant buffer's bytes into the globals, with HLSL's packing: a value never crosses a 16-byte
    register, and each element of an array starts one"""
    lines = ['inline void load_constants(const void* raw)', '{',
             '    const float* f = static_cast<const float*>(raw);',
             '    const int* n = static_cast<const int*>(raw);',
             '    (void)f; (void)n;']
    offset = 0
    for kind, size, name, count in members:
        src = 'f' if kind == 'float' else 'n'
        vec = {('float', 1): None, ('float', 2): 'float2', ('float', 3): 'float3', ('float', 4): 'float4',
               ('int', 1): None, ('int', 2): 'int2', ('int', 3): 'int3', ('int', 4): 'int4',
               ('uint', 1): None, ('uint', 2): 'uint2', ('uint', 3): 'uint3', ('uint', 4): 'uint4'}[(kind, size)]
        cast = '' if kind != 'uint' else '(uint)'

        def read(base):
            if vec is None:
                return f'{cast}{src}[{base}]'
            return vec + '(' + ', '.join(f'{cast}{src}[{base + k}]' for k in range(size)) + ')'

        if count:
            offset = (offset + 3) // 4 * 4
            for i in range(count):
                lines.append(f'    {name}[{i}] = {read(offset)};')
                offset += 4
        else:
            if offset % 4 + size > 4:
                offset = (offset + 3) // 4 * 4
            lines.append(f'    {name} = {read(offset)};')
            offset += size
    lines.append('}')
    return '\n'.join(lines), (offset + 3) // 4 * 16


def translate(hlsl):
    s = re.sub(r'//[^\n]*', '', hlsl)
    # the cbuffer's members are globals here
    m = re.search(r'cbuffer\s+\w+\s*:\s*register\(\w+\)\s*\{', s)
    while m:
        end = matching_brace(s, m.end() - 1)
        body = s[m.end():end]
        rest = s[end + 1:]
        if rest.startswith(';'):
            rest = rest[1:]
        s = s[:m.start()] + body + rest
        m = re.search(r'cbuffer\s+\w+\s*:\s*register\(\w+\)\s*\{', s)
    # resources
    s = re.sub(r'Texture2D<float>\s+(\w+)\s*:\s*register\(\w+\)\s*;', r'Texture2DF \1;', s)
    s = re.sub(r'Texture2D\s+(\w+)\s*:\s*register\(\w+\)\s*;', r'Texture2D \1;', s)
    s = re.sub(r'SamplerState\s+(\w*[Ll]inear\w*)\s*:\s*register\(\w+\)\s*;', r'SamplerState \1{true};', s)
    s = re.sub(r'SamplerState\s+(\w+)\s*:\s*register\(\w+\)\s*;', r'SamplerState \1{false};', s)
    # the vertex shader is not run
    m = re.search(r'VS_OUTPUT\s+vs\s*\(', s)
    if m:
        brace = s.index('{', m.end())
        end = matching_brace(s, brace)
        s = s[:m.start()] + s[end + 1:]
    # semantics
    s = re.sub(r'\s*:\s*(SV_POSITION|SV_Target|TEXCOORD\d+|SV_VertexID)', '', s)
    # loop attributes
    s = re.sub(r'\[(unroll|loop|branch|flatten)(\([^)]*\))?\]\s*', '', s)
    # inout
    s = re.sub(r'\binout\s+(\w+)\s+(\w+)', r'\1& \2', s)
    s = re.sub(r'\bout\s+(\w+)\s+(\w+)', r'\1& \2', s)
    # a scalar's swizzle: 0.0f.xxx
    s = re.sub(r'(\b\d+(?:\.\d+)?f?)\.(xxxx|xxx|xx)\b',
               lambda m: {'xx': 'float2', 'xxx': 'float3', 'xxxx': 'float4'}[m.group(2)] + '(' + m.group(1) + ')', s)
    # a vector's swizzles become calls
    s = re.sub(r'\.(xyz|xy|zw|rgb|xz|yz)\b(?!\s*\()', r'.\1()', s)
    # intrinsics
    for name in INTRINSICS:
        s = re.sub(r'(?<![\w.])' + name + r'\s*\(', 'h_' + name + '(', s)
    return s


if __name__ == '__main__':
    header = open(sys.argv[1], encoding='utf-8').read()
    hlsl = header if sys.argv[1].endswith('.hlsl') else pieces_of(header)
    if '--hlsl' in sys.argv:
        open(sys.argv[sys.argv.index('--hlsl') + 1], 'w').write(hlsl)
    loader, size = loader_of(cbuffer_members(hlsl))
    space = sys.argv[sys.argv.index('--namespace') + 1] if '--namespace' in sys.argv else 'hs'
    with open(sys.argv[2], 'w') as out:
        out.write('namespace ' + space + '\n{\n' + translate(hlsl) + '\n' + loader + '\ninline constexpr int CBUFFER_BYTES = ' +
                  str(size) + ';\n}  // namespace ' + space + '\n')
