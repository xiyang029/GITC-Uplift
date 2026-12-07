"""Fetch the latest stable XeMFG inputs by default; statically validate and embed them.

--asi uses an explicitly selected, receipted cache without networking; --offline uses
the default cache. Payload hashes come from that release's source, not a version pin.
"""
import argparse
import ast
import json
import re
import struct
from pathlib import Path
from fetch_xemfg_release import DEFAULT_CACHE, fetch_latest, read_cached, sha256

PROGRAM_COUNT = 54
SHADER_NAMES = ('splat_motion_aware', 'splat_motion_aware_inverted',
                'unet_3ed03daf', 'unet_748b0baf', 'unet_cb391582',
                'unet_aa016078', 'unet_efbe3788')
LOCAL_CUDA = Path(__file__).resolve().parents[1]/'src/xmx/vendor/cuda'


def literals(path):
    """Read literal assignments and earlier literal names; never execute upstream code."""
    values = {}
    def value(node):
        if isinstance(node, ast.Name): return values[node.id]
        if isinstance(node, (ast.List, ast.Tuple)): return [value(v) for v in node.elts]
        return ast.literal_eval(node)
    for node in ast.parse(path.read_text(encoding='utf-8')).body:
        if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
            try: values[node.targets[0].id] = value(node.value)
            except (ValueError, KeyError, TypeError): pass
    return values


def compact_cpp(text):
    return re.sub(r'\s+', '', re.sub(r'//[^\n]*|/\*.*?\*/', '', text, flags=re.S))


def launch_contract(text):
    """Compare layer identities/geometry across upstream's LayerInfo refactor."""
    def initializer(name):
        try: return text.split(name, 1)[1].split('=', 1)[1].split(';', 1)[0]
        except IndexError: raise ValueError(f'Missing CUDA initializer: {name}') from None
    def block(name):
        try: start = text.index('{', text.index(name))
        except ValueError: raise ValueError(f'Missing CUDA declaration: {name}') from None
        depth = 0
        for end in range(start, len(text)):
            if text[end] == '{': depth += 1
            elif text[end] == '}':
                depth -= 1
                if depth == 0: return text[start + 1:end]
        raise ValueError(f'Incomplete CUDA declaration: {name}')
    kernels = re.findall(r'"(L_\w+)"', initializer('kKernels[]'))
    rows = []
    table = initializer('kLayers[]')
    for match in re.finditer(r'\{\{?"([0-9a-f]+)",(.*?)Family::(\w+),([^}]+)\}', table, re.S):
        name, prefix, family, suffix = match.groups()
        digests = re.findall(r'"([0-9a-f]{64})"', prefix)
        kernel = re.search(r'(\d+),$', prefix)
        if not kernel: raise ValueError('Unrecognized CUDA layer initializer')
        index = int(kernel[1])
        if index >= len(kernels): raise ValueError('Invalid CUDA layer kernel index')
        named_kernel = re.findall(r'"(L_\w+)"', prefix)
        if named_kernel and named_kernel != [kernels[index]]:
            raise ValueError('CUDA layer kernel name/index disagree')
        rows.append((name, digests, index, family, suffix))
    if len(rows) != 17: raise ValueError('Unsupported CUDA layer table shape')
    # Initializer values are only meaningful with the same field order and launch math.
    fields = block('structLayer').split('uint8_tkernel;', 1)
    if len(fields) != 2: raise ValueError('Unsupported CUDA layer layout')
    return (kernels, initializer('kFlowConstants'), rows, fields[1],
            block('enumclassFamily'), block('DispatchShapeOk('), block('FillLaunch('))


def release_contract(asi):
    info = read_cached(asi)
    source = asi.parent/'source'
    upstream_params = compact_cpp((source/'cuda/xefg_cuda_params.h').read_text(encoding='utf-8'))
    local_params = compact_cpp((LOCAL_CUDA/'xefg_cuda_params.h').read_text(encoding='utf-8'))
    upstream_layers = launch_contract(compact_cpp((source/'cuda/cuda_layers.h').read_text(encoding='utf-8')))
    local_layers = launch_contract(compact_cpp((LOCAL_CUDA/'cuda_layers.h').read_text(encoding='utf-8')))
    if upstream_params != local_params or upstream_layers != local_layers:
        raise ValueError('Latest release changed the CUDA launch ABI/geometry; update the host route before embedding')
    cuda = literals(source/'cuda/generate_cuda_layers.py')
    programs = literals(source/'generate_xess_programs.py')
    shaders = literals(source/'generate_xess_shaders.py')['SHADERS']
    if cuda['KERNELS'] != local_layers[0] or programs['PROGRAM_COUNT'] != PROGRAM_COUNT:
        raise ValueError('Unsupported upstream kernel/program set')
    if [s[0] for s in shaders] != list(SHADER_NAMES):
        raise ValueError('Unsupported replacement shader set')
    for digest in [cuda['PINNED_FATBIN'], programs['MANIFEST_SHA256'], *(s[4] for s in shaders)]:
        if not re.fullmatch('[0-9a-f]{64}', digest): raise ValueError('Invalid upstream payload digest')
    return info, programs['MANIFEST_SHA256'], [(s[0], s[4]) for s in shaders], cuda


def resources(data):
    def u16(p): return struct.unpack_from('<H', data, p)[0]
    def u32(p): return struct.unpack_from('<I', data, p)[0]
    if data[:2] != b'MZ': raise ValueError('Not a PE image')
    nt = u32(60)
    if data[nt:nt+4] != b'PE\0\0' or u16(nt+24) != 0x20b:
        raise ValueError('Expected a PE32+ image')
    sections = nt + 24 + u16(nt+20)
    def offset(rva, size=1):
        for i in range(u16(nt+6)):
            p = sections+i*40
            va, rawsize, raw = u32(p+12), u32(p+16), u32(p+20)
            if va <= rva and rva+size <= va+rawsize:
                out = raw+rva-va
                if out+size > len(data): break
                return out
        raise ValueError('Resource outside file-backed section')
    base = offset(u32(nt+24+112+16))
    def entries(relative):
        p = base+relative
        n = u16(p+12)+u16(p+14)
        if n > 4096: raise ValueError('Resource directory too large')
        return [struct.unpack_from('<II', data, p+16+8*i) for i in range(n)]
    result = {}
    for typ, branch in entries(0):
        if typ != 10: continue
        if not branch & 0x80000000: raise ValueError('Invalid type directory')
        for name, langs in entries(branch & 0x7fffffff):
            if name & 0x80000000: continue
            values = entries(langs & 0x7fffffff)
            if len(values) != 1: raise ValueError('Ambiguous resource language')
            _, leaf = values[0]
            if leaf & 0x80000000: raise ValueError('Invalid data entry')
            rva, size = struct.unpack_from('<II', data, base+leaf)
            if size > 16_000_000: raise ValueError('Oversized resource')
            p = offset(rva, size)
            result[name] = data[p:p+size]
    return result


def validate_dxbc(blob):
    if len(blob) < 32 or len(blob) > 1_000_000 or blob[:4] != b'DXBC' or struct.unpack_from('<I', blob, 24)[0] != len(blob):
        raise ValueError('Invalid DXIL container')


def validate_payloads(by_hash, manifest_sha, shaders, cuda):
    rows = by_hash[manifest_sha].decode('ascii').splitlines()
    if len(rows) != PROGRAM_COUNT: raise ValueError('Unsupported program count')
    keys = set()
    for row in rows:
        key, digest = row.split('\t')
        if not re.fullmatch('[0-9]{4,24}', key) or key in keys or not re.fullmatch('[0-9a-f]{64}', digest):
            raise ValueError('Invalid/duplicate program manifest row')
        keys.add(key)
        validate_dxbc(by_hash[digest])
    for _, digest in shaders: validate_dxbc(by_hash[digest])
    blob = by_hash[cuda['PINNED_FATBIN']]
    if len(blob) < 16 or blob[:4] != b'\x50\xed\x55\xba': raise ValueError('Invalid CUDA fatbin')
    for kernel in cuda['KERNELS']:
        if kernel.encode() + b'\0' not in blob: raise ValueError(f'Missing CUDA kernel: {kernel}')


def embed_assets(output, stem, symbol, assets, first_id):
    """Emit a hash-verified asset table and deduplicated RCDATA references."""
    header = ['#pragma once', '#include "runtime_payload.h"',
              'namespace xess_payload::embedded {', f'inline constexpr Asset {symbol}[] = {{']
    rc = ['#include <windows.h>', 'LANGUAGE LANG_NEUTRAL, SUBLANG_NEUTRAL']
    resource_ids = {}
    for name, digest, blob in assets:
        path = output/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(blob)
        if digest not in resource_ids:
            resource_ids[digest] = first_id + len(resource_ids)
            rc.append(f'{resource_ids[digest]} RCDATA "{path.resolve().as_posix()}"')
        header.append(f'    {{{resource_ids[digest]}, "{name}", "{digest}", {len(blob)}}},')
    header += ['};', '}']
    (output/f'{stem}.generated.h').write_bytes(('\n'.join(header) + '\n').encode())
    (output/f'{stem}.rc').write_bytes(('\n'.join(rc) + '\n').encode())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--asi', type=Path, help='explicit cached DLL with adjacent release-info.json; no network')
    ap.add_argument('--output', type=Path)
    ap.add_argument('--offline', action='store_true', help='reuse verified cache without checking latest')
    ap.add_argument('--fetch-only', action='store_true', help='update/validate dependency cache without embedding')
    args = ap.parse_args()
    if not args.fetch_only and args.output is None: ap.error('--output is required unless --fetch-only')
    if args.asi is None:
        args.asi = DEFAULT_CACHE/'MFGUnlocker.dll' if args.offline else fetch_latest()
    info, manifest_sha, shaders, cuda = release_contract(args.asi)
    data = args.asi.read_bytes()
    by_hash = {sha256(v): v for v in resources(data).values()}
    validate_payloads(by_hash, manifest_sha, shaders, cuda)
    print(f'XeMFG: validated {info["tag"]}; CUDA fatbin SHA-256 {cuda["PINNED_FATBIN"]}')
    if args.fetch_only: return
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = by_hash[manifest_sha]
    programs = [('programs/programs.tsv', manifest_sha, manifest)]
    for row in manifest.decode('ascii').splitlines():
        key, digest = row.split('\t')
        programs.append((f'programs/{key}.dxil', digest, by_hash[digest]))
    embed_assets(args.output, 'embedded_xess_programs', 'assets', sorted(programs), 7000)
    embed_assets(args.output, 'embedded_xess_shaders', 'shaders',
                 [(f'shaders/{name}.dxil', digest, by_hash[digest]) for name, digest in shaders], 7100)
    # The tensor-core route's kernels (src/xmx/vendor/cuda/): NvAPI_D3D12_LaunchCubinShader runs
    # these instead of the DXIL programs above on a supported NVIDIA adapter.
    digest = cuda['PINNED_FATBIN']
    blob = by_hash[digest]
    path = args.output/'xefg_cuda_layers.fatbin'
    path.write_bytes(blob)
    (args.output/'embedded_xefg_cuda.generated.h').write_text(
        '#pragma once\n#include "runtime_payload.h"\nnamespace xefg_cuda::embedded { '
        f'inline constexpr char releaseTag[] = "{info["tag"]}"; '
        f'inline constexpr xess_payload::Asset fatbin{{7300,"xefg_cuda_layers.fatbin","{digest}",{len(blob)}}}; }}', encoding='utf-8')
    (args.output/'embedded_xefg_cuda.rc').write_text(
        f'7300 RCDATA "{path.resolve().as_posix()}"', encoding='utf-8')
    (args.output/'input-provenance.json').write_text(json.dumps({
        'source_asi': str(args.asi.resolve()), 'sha256': info['dll_sha256'],
        'release': info, 'fatbin_sha256': digest, 'fatbin_bytes': len(blob),
        'manifest_sha256': manifest_sha, 'programs': PROGRAM_COUNT,
        'method': 'Static PE resource parsing; no code loaded or executed',
        'notice': 'Intel-derived program data: vendor/XEFG-PROGRAMS-NOTICE.txt'
    }, indent=2), encoding='utf-8')
    print(f'Embedded {PROGRAM_COUNT} hash-verified DXIL programs from data resources')


if __name__ == '__main__':
    try: main()
    except (OSError, ValueError, KeyError, struct.error) as error:
        raise SystemExit(f'XeMFG inputs: {error}') from error
