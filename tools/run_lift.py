#!/usr/bin/env python3
"""Lift the 31 rebased SC3U modules to C with pcrecomp's drive32 and write the
combined dispatch, sources list and module manifest.

    PY=/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/.venv/bin/python
    $PY tools/run_lift.py [--out work/lifted] [--split 350] [--jobs N] [--only MOD ...]

Reads what tools/run_catalog.py wrote (pe/<mod>, catalogs/<mod>.*). Writes
into work/lifted/ (gitignored, never committed):
  <mod>/recomp_NNNN.c     the lifted shards of one module
  recomp_funcs.h          a prototype per entry, every module
  recomp_dispatch.c       recomp_dispatch_table[] (sorted by VA) / recomp_dispatch_count
  lifted_sources.cmake    SC3K_LIFTED_DIR, SC3K_LIFTED_SOURCES: every shard + recomp_dispatch.c
  modules_manifest.json   the 31 lifted modules (+ hle_modules) for the host loader
  modules_manifest.tsv    the same, one line per lifted module, in load order
  lift_report.json        per-module entries/stubs/catches/setjmp pads, .text coverage by
                          lifted instructions, UNIMPLEMENTED histogram and owners

Then tools/sc3k_hooks.py rewrites the hooked instructions of the fresh shards (fail-closed).

Exits non-zero if any module has a lift error, or any game module (everything
but MSVCRT.DLL) has an UNIMPLEMENTED instruction.
"""
import argparse
import concurrent.futures as cf
import json
import os
import re
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCR = os.path.join(ROOT, 'third_party', 'pcrecomp', 'tools')
for d in ('pe', 'disasm', 'lift'):
    sys.path.insert(0, os.path.join(PCR, d))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from run_catalog import CRT, DENSE, HLE, MAIN, lifted_order, load_list, text_range  # noqa: E402
from sc3k_hooks import HookError, apply_hooks  # noqa: E402

GUEST_DIR = 'C:\\SC3K\\Apps\\'
SHARD = re.compile(r'recomp_\d{4}\.c')


def coverage(out, cs, ce, read):
    """Bytes of .text that some lifted instruction covers (the per-instruction
    `/* 0xVA: mnem ops */` comments, each re-decoded for its length)."""
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    addrs = set()
    rx = re.compile(r'/\* 0x([0-9A-F]{8}): ')
    for fn in sorted(os.listdir(out)):
        if SHARD.fullmatch(fn):
            with open(os.path.join(out, fn)) as f:
                addrs.update(int(m.group(1), 16) for m in rx.finditer(f.read()))
    cov = bytearray(ce - cs)
    for a in addrs:
        if cs <= a < ce:
            ins = next(md.disasm_lite(read(a, 16), a, 1), None)
            n = min(ins[1] if ins else 1, ce - a)
            cov[a - cs:a - cs + n] = b'\1' * n
    pad = sum(1 for i, c in enumerate(cov) if not c and read(cs + i, 1) in (b'\xcc', b'\x90'))
    return len(addrs), sum(cov), pad


def eh_census(img, catalog):
    """EH frames eh32.frame() recognises in the catalogued functions, with and
    without the VC6 _EH_prolog path: all frames, those whose FuncInfo has try
    blocks, and those with a catch continuation (a landing pad). A try frame
    without one only has `catch (...) { ...; throw; }` funclets."""
    import struct
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    from eh32 import frame, funcinfo
    from pe_analyze import analyze_pe, build_iat_map
    pe = pefile.PE(img)
    mm, base = pe.get_memory_mapped_image(), pe.OPTIONAL_HEADER.ImageBase
    read = lambda va, n: mm[va - base:va - base + n] if 0 <= va - base < len(mm) else None  # noqa: E731
    iat = build_iat_map(analyze_pe(img))
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    out = dict.fromkeys(('frames', 'try_frames', 'resume_frames', 'frames_without_vc6_fix',
                         'try_frames_without_vc6_fix', 'resume_frames_without_vc6_fix'), 0)
    for f in json.load(open(catalog))['functions']:
        a = f['address']
        ins = list(md.disasm(read(a, 112) or b'', a))[:24]
        for sfx, im in (('', iat), ('_without_vc6_fix', None)):
            vc6 = len(ins) >= 2 and ins[0].mnemonic == 'mov' and ins[0].op_str.startswith('eax, ') \
                and ins[1].mnemonic == 'call'
            r = None if (im is None and vc6) else frame(md, read, ins, iat_map=im)
            if r is None:
                continue
            out['frames' + sfx] += 1
            out['resume_frames' + sfx] += bool(r[0])
            for i in ins:
                v = i.op_str.rsplit(' ', 1)[-1]
                imm = i.mnemonic in ('push', 'mov') and re.fullmatch(r'0x[0-9a-f]+', v)
                fi = funcinfo(read, int(v, 16)) if imm else None
                if fi is not None:
                    out['try_frames' + sfx] += struct.unpack('<I', read(fi + 12, 4))[0] > 0
                    break
    return out


def lift_one(job):
    name, out, split = job
    import pefile
    from drive32 import lift_image
    t = time.time()
    img = os.path.join(out, 'pe', name)
    cat = os.path.join(out, 'catalogs', name + '.functions.json')
    mod_out = os.path.join(out, name)
    log = []
    st, entries = lift_image(img, cat, mod_out, seeds=sorted(load_list(os.path.join(out, 'catalogs', name + '.seeds.json'))),
                             split=split, log=log.append, part_table=False)
    shards = sorted(fn for fn in os.listdir(mod_out) if SHARD.fullmatch(fn))
    unimpl_fns = {}
    rx_fn = re.compile(r'^void (sub_[0-9A-F]{8})\(void\) \{', re.M)
    for fn in shards:
        src = open(os.path.join(mod_out, fn)).read()
        starts = [(m.start(), m.group(1)) for m in rx_fn.finditer(src)]
        for m in re.finditer(r'UNIMPLEMENTED: (\w+)', src):
            owner = None
            for pos, nm in starts:
                if pos > m.start():
                    break
                owner = nm
            unimpl_fns.setdefault(m.group(1), set()).add(owner)
    pe = pefile.PE(img, fast_load=True)
    mm, base = pe.get_memory_mapped_image(), pe.OPTIONAL_HEADER.ImageBase
    cs, ce = text_range(pe)
    read = lambda va, n: mm[va - base:va - base + n]  # noqa: E731
    n_insn, covered, pad = coverage(mod_out, cs, ce, read)
    code = ce - cs
    rep = {
        'base': '0x%08X' % base, 'entries': len(entries), 'shards': len(shards),
        'lifted': st['lifted'], 'added_outside_catalog': st['added'], 'alias_stubs': st['alias_stubs'],
        'errors': st['errors'], 'no_terminator': st['no_terminator'], 'catch_frames': st['catch'],
        'eh': eh_census(img, cat), 'setjmp_pads': st['setjmp_pads'],
        'unimplemented': st['unimplemented'],
        'unimplemented_functions': {k: sorted(v) for k, v in unimpl_fns.items()},
        'lifted_instructions': n_insn, 'text_bytes': code, 'lifted_bytes': covered,
        'lifted_coverage_pct': round(100.0 * covered / code, 3), 'uncovered_padding_bytes': pad,
        'lifted_coverage_excl_padding_pct': round(100.0 * covered / max(1, code - pad), 3),
        'wall_s': round(time.time() - t, 1), 'log': log}
    return name, rep, entries, shards


def manifest(out, order):
    import pefile
    mods = []
    for n in order:
        pe = pefile.PE(os.path.join(out, 'pe', n), fast_load=True)
        oh = pe.OPTIONAL_HEADER
        rs = oh.DATA_DIRECTORY[2]
        mods.append({'name': n, 'guest_path': GUEST_DIR + n, 'pe_relpath': 'pe/' + n,
                     'base_hex': '0x%08X' % oh.ImageBase, 'span': oh.SizeOfImage,
                     'entry_hex': '0x%08X' % (oh.ImageBase + oh.AddressOfEntryPoint),
                     'rsrc_rva_hex': '0x%08X' % rs.VirtualAddress, 'rsrc_size': rs.Size,
                     'is_main': n == MAIN})
        pe.close()
    bases = dict(DENSE)
    doc = {'layout_span': ['0x%08X' % DENSE[0][1], '0x%08X' % max(int(m['base_hex'], 16) + m['span'] for m in mods)],
           'modules': mods,
           'hle_modules': [{'name': n, 'guest_path': GUEST_DIR + n, 'base_hex': '0x%08X' % bases[n]} for n in HLE]}
    with open(os.path.join(out, 'modules_manifest.json'), 'w', newline='\n') as f:
        json.dump(doc, f, indent=2, sort_keys=True)
        f.write('\n')
    with open(os.path.join(out, 'modules_manifest.tsv'), 'w', newline='\n') as f:
        for m in mods:
            f.write('\t'.join([m['name'], m['guest_path'], m['pe_relpath'], m['base_hex'], '0x%08X' % m['span'],
                               m['entry_hex'], m['rsrc_rva_hex'], '0x%08X' % m['rsrc_size'],
                               '1' if m['is_main'] else '0']) + '\n')
    return doc


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', default=os.path.join(ROOT, 'work', 'lifted'))
    ap.add_argument('--split', type=int, default=350, help='functions per shard')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
    ap.add_argument('--only', nargs='*', help='re-lift only these modules (the combined files cover all)')
    a = ap.parse_args()
    order = lifted_order()
    todo = [n for n in order if not a.only or n in a.only]
    todo.sort(key=lambda n: -os.path.getsize(os.path.join(a.out, 'pe', n)))
    rep_path = os.path.join(a.out, 'lift_report.json')
    old = json.load(open(rep_path)).get('modules', {}) if a.only and os.path.exists(rep_path) else {}
    mods, t = dict(old), time.time()
    with cf.ProcessPoolExecutor(a.jobs) as ex:
        for name, rep, _entries, _shards in ex.map(lift_one, [(n, a.out, a.split) for n in todo]):
            mods[name] = rep
            e = rep['eh']
            print('[lift] %-16s %6d entries %5d stubs  EH frames %4d (was %3d) try %3d (was %3d) '
                  'catch pads %3d (was %2d)  %d setjmp  %3d shards  '
                  'coverage %.3f%%  errors %d  unimplemented %s  %.0fs'
                  % (name, rep['entries'], rep['alias_stubs'], e['frames'], e['frames_without_vc6_fix'],
                     e['try_frames'], e['try_frames_without_vc6_fix'], rep['catch_frames'],
                     e['resume_frames_without_vc6_fix'], rep['setjmp_pads'], rep['shards'],
                     rep['lifted_coverage_pct'], rep['errors'], rep['unimplemented'] or '-', rep['wall_s']),
                  flush=True)
    mods = {n: mods[n] for n in order}
    try:
        apply_hooks(a.out)
    except HookError as e:
        print('[hooks] FAILED: %s' % e, file=sys.stderr)
        return 1

    entries, shards = [], []
    rx = re.compile(r'^void sub_([0-9A-F]{8})\(void\) \{', re.M)
    for n in order:
        d = os.path.join(a.out, n)
        fs = sorted(fn for fn in os.listdir(d) if SHARD.fullmatch(fn))
        shards += ['%s/%s' % (n, fn) for fn in fs]
        for fn in fs:
            entries += [int(v, 16) for v in rx.findall(open(os.path.join(d, fn)).read())]
    entries.sort()
    dup = len(entries) - len(set(entries))
    with open(os.path.join(a.out, 'recomp_funcs.h'), 'w', newline='\n') as f:
        f.write('/* AUTO-GENERATED by tools/run_lift.py (pcrecomp drive32) - DO NOT EDIT */\n'
                '#pragma once\n#include <stdint.h>\n\n/* %d lifted entries in %d modules */\n'
                % (len(entries), len(order)))
        f.writelines('void sub_%08X(void);\n' % va for va in entries)
    with open(os.path.join(a.out, 'recomp_dispatch.c'), 'w', newline='\n') as f:
        f.write('/* AUTO-GENERATED by tools/run_lift.py - DO NOT EDIT */\n'
                '#include "recomp_types.h"\n#include "recomp_funcs.h"\n\n'
                'const recomp_dispatch_entry_t recomp_dispatch_table[] = {\n')
        f.writelines('    { 0x%08Xu, sub_%08X },\n' % (va, va) for va in entries)
        f.write('};\n\nconst uint32_t recomp_dispatch_count = %du;\n' % len(entries))
    with open(os.path.join(a.out, 'lifted_sources.cmake'), 'w', newline='\n') as f:
        f.write('# AUTO-GENERATED by tools/run_lift.py - every lifted C file of the %d SC3U modules\n'
                '# (gitignored; regenerate with tools/run_catalog.py + tools/run_lift.py)\n'
                'set(SC3K_LIFTED_DIR "%s")\nset(SC3K_LIFTED_SOURCES\n' % (len(order), os.path.abspath(a.out)))
        f.writelines('    "${SC3K_LIFTED_DIR}/%s"\n' % s for s in shards + ['recomp_dispatch.c'])
        f.write(')\n')
    manifest(a.out, order)

    game = [n for n in order if n != CRT]
    errors = sum(m['errors'] for m in mods.values())
    game_unimpl = {n: mods[n]['unimplemented'] for n in game if mods[n]['unimplemented']}
    agg_unimpl = {}
    for m in mods.values():
        for k, v in m['unimplemented'].items():
            agg_unimpl[k] = agg_unimpl.get(k, 0) + v
    tb = sum(m['text_bytes'] for m in mods.values())
    lb = sum(m['lifted_bytes'] for m in mods.values())
    pad = sum(m['uncovered_padding_bytes'] for m in mods.values())
    agg = {'modules': len(mods), 'entries': len(entries), 'duplicate_entries': dup, 'shards': len(shards),
           'alias_stubs': sum(m['alias_stubs'] for m in mods.values()),
           'catch_frames': sum(m['catch_frames'] for m in mods.values()),
           'eh': {k: sum(m['eh'][k] for m in mods.values()) for k in next(iter(mods.values()))['eh']},
           'setjmp_pads': sum(m['setjmp_pads'] for m in mods.values()),
           'errors': errors, 'unimplemented': agg_unimpl, 'game_unimplemented': game_unimpl,
           'text_bytes': tb, 'lifted_bytes': lb, 'lifted_coverage_pct': round(100.0 * lb / tb, 3),
           'lifted_coverage_excl_padding_pct': round(100.0 * lb / (tb - pad), 3),
           'wall_s': round(time.time() - t, 1)}
    with open(rep_path, 'w') as f:
        json.dump({'aggregate': agg, 'modules': mods}, f, indent=1)
    print('[report] %d modules, %d entries (%d duplicate) in %d shards, %d catch pads (%d before the VC6 fix), '
          '%d setjmp pads, lifted coverage %.3f%% of %d .text bytes, errors %d, unimplemented %s (game: %s)'
          % (len(mods), len(entries), dup, len(shards), agg['catch_frames'], agg['eh']['resume_frames_without_vc6_fix'],
             agg['setjmp_pads'], agg['lifted_coverage_pct'], tb, errors, agg_unimpl or 'none', game_unimpl or 'none'))
    return 1 if errors or game_unimpl or dup else 0


if __name__ == '__main__':
    raise SystemExit(main())
