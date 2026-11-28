#!/usr/bin/env python3
"""Rebase the SC3U runtime graph densely and catalog every lifted module.

    PY=/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/.venv/bin/python
    $PY tools/run_catalog.py [--game work/game/Apps] [--out work/lifted] [--jobs N] [--only MOD ...]

Writes (all gitignored, under work/lifted/):
  dense_layout.json            {module: base} for all 34 runtime modules (0x00400000-0x00DB0000)
  pe/<module>                  the 31 lifted PEs relocated to their dense base (tools/pe/rebase.py)
  rebase_report.json           spans, overlap check, .reloc/.rdata/export integrity per module
  catalogs/<module>/           rtti/vtable/seed/disasm32 intermediates
  catalogs/<module>.functions.json  the disasm32 catalog the lift reads
  catalogs/<module>.seeds.json      every seed handed to the lift
  catalog_report.json          per-module seed counts, catalog coverage, gap classes

The dense layout keeps all images inside one 9.7 MB span, so host_lite's
direct-mapped dispatch (RECOMP_DIRECT_MAX_SPAN 32 MB) stays active.
MSVCP60/MSVCIRT/UV keep their slots for the HLE pseudo-modules but are not
rebased or lifted; ddraw.dll (DDrawCompat) and Baapp.exe are out of scope.

Seeds per module (MSVC 6.0: no SafeSEH, RTTI off in the game): the entry
point, every export in code, rtti.py methods, .reloc targets in code (from data,
or the imm32 of `push imm32` / `mov r32(not eax), imm32`), relocated
vtable_scan.py slots, and every `mov eax, handler; call _EH_prolog` entry
(eh32.eh_prolog_entries). __except blocks, catch continuations and
`call _setjmp3` return addresses are resume points inside their function and
are never seeded.
"""
import argparse
import concurrent.futures as cf
import json
import os
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCR = os.path.join(ROOT, 'third_party', 'pcrecomp', 'tools')
for d in ('pe', 'disasm', 'lift', 'cpp'):
    sys.path.insert(0, os.path.join(PCR, d))
PY = sys.executable

SPAN_LO, SPAN_HI = 0x00400000, 0x00DB0000
DIRECT_MAX_SPAN = 32 << 20
MAIN = 'SC3U.exe'
CRT = 'MSVCRT.DLL'
HLE = ('MSVCP60.DLL', 'MSVCIRT.DLL', 'UV.DLL')
DENSE = (
    ('SC3U.exe', 0x00400000), ('MSVCRT.DLL', 0x00520000), ('MSVCP60.DLL', 0x00560000),
    ('MSVCIRT.DLL', 0x005D0000), ('UV.DLL', 0x005F0000), ('GZServiceD.dll', 0x00620000),
    ('GZResourceD.dll', 0x00640000), ('GZGraphicD.dll', 0x00670000), ('GZWIND.DLL', 0x006E0000),
    ('GZTOOLSD.DLL', 0x00720000), ('GZSOUNDD.DLL', 0x00730000), ('GZWWWD.DLL', 0x00750000),
    ('AUDIO.DLL', 0x00780000), ('GIMEX.DLL', 0x007B0000), ('SIMCITY.DLL', 0x007D0000),
    ('SCENARIO.DLL', 0x007F0000), ('SIMADV.DLL', 0x00820000), ('SIMBABLD.DLL', 0x00860000),
    ('SIMDIRT.DLL', 0x00930000), ('SIMDSTR.DLL', 0x00960000), ('SIMECO.DLL', 0x009B0000),
    ('SIMGEOM.DLL', 0x009E0000), ('SIMINIT.DLL', 0x00A20000), ('SIMMISC.DLL', 0x00A60000),
    ('SIMNTWRK.DLL', 0x00AC0000), ('SIMRCI.DLL', 0x00B00000), ('SIMSERV.DLL', 0x00B60000),
    ('SIMSPR.DLL', 0x00B90000), ('SIMUI.DLL', 0x00C10000), ('SIMUTIL.DLL', 0x00CE0000),
    ('STRTSIM.DLL', 0x00D10000), ('SimTransit.dll', 0x00D50000), ('simvariables.dll', 0x00D80000),
    ('MaxisAddOn.dll', 0x00DA0000),
)
LIFTED = [n for n, _ in DENSE if n not in HLE]


def lifted_order():
    """MSVCRT first, the GZCOM DLLs case-insensitively, SC3U last: the order
    the host maps and runs DllMain in (the CRT before its consumers)."""
    mid = sorted((n for n in LIFTED if n not in (MAIN, CRT)), key=str.lower)
    return [CRT] + mid + [MAIN]


def run(args, log=None):
    r = subprocess.run(args, capture_output=True, text=True)
    out = r.stdout + r.stderr
    if log:
        with open(log, 'w') as f:
            f.write(out)
    if r.returncode:
        raise RuntimeError('%s failed (%d):\n%s' % (' '.join(args), r.returncode, out[-3000:]))
    return out


def load_list(path):
    if not os.path.exists(path):
        return set()
    out = set()
    for e in json.load(open(path)):
        if isinstance(e, dict):
            e = e.get('address', e.get('address_hex'))
        out.add(int(e, 0) if isinstance(e, str) else int(e))
    return out


def text_range(pe):
    base = pe.OPTIONAL_HEADER.ImageBase
    t = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
    return base + t.VirtualAddress, base + t.VirtualAddress + t.Misc_VirtualSize


def step_rebase(game, out):
    import pefile
    pe_dir = os.path.join(out, 'pe')
    os.makedirs(pe_dir, exist_ok=True)
    with open(os.path.join(out, 'dense_layout.json'), 'w') as f:
        json.dump({n: '0x%08X' % b for n, b in DENSE}, f, indent=1)
        f.write('\n')
    bases = dict(DENSE)
    # Every slot, HLE ones included, must fit before the next: the host maps
    # the pseudo-modules there too.
    spans, sizes = [], {}
    for n, b in DENSE:
        p = pefile.PE(os.path.join(game, n), fast_load=True)
        sizes[n] = p.OPTIONAL_HEADER.SizeOfImage
        spans.append((b, b + sizes[n], n))
        p.close()
    spans.sort()
    overlaps = ['%s/%s' % (a[2], b[2]) for a, b in zip(spans, spans[1:]) if a[1] > b[0]]
    lo, hi = spans[0][0], max(s[1] for s in spans)
    if overlaps or lo < SPAN_LO or hi > SPAN_HI or hi - lo > DIRECT_MAX_SPAN:
        raise SystemExit('dense layout broken: overlaps %s span 0x%08X-0x%08X' % (overlaps, lo, hi))
    run([PY, os.path.join(PCR, 'pe', 'rebase.py'), game, pe_dir]
        + ['%s=0x%08X' % (n, bases[n]) for n in LIFTED], os.path.join(out, 'rebase.log'))
    mods = {}
    for n in LIFTED:
        mods[n] = check_rebased(os.path.join(game, n), os.path.join(pe_dir, n), bases[n])
    bad = [n for n, m in mods.items() if not m['ok']]
    rep = {'span': ['0x%08X' % lo, '0x%08X' % hi], 'span_bytes': hi - lo, 'overlaps': overlaps,
           'modules_rebased': len(mods), 'bad': bad, 'modules': mods}
    with open(os.path.join(out, 'rebase_report.json'), 'w') as f:
        json.dump(rep, f, indent=1)
    print('[rebase] %d modules into 0x%08X-0x%08X (%.2f MB), %d overlaps, %d integrity failures'
          % (len(mods), lo, hi, (hi - lo) / 1048576.0, len(overlaps), len(bad)), flush=True)
    if bad:
        raise SystemExit('rebase integrity failed: %s' % bad)
    return rep


def check_rebased(src, dst, base):
    """The rebased file differs from the original only at its HIGHLOW fixups
    (by the base delta), the header ImageBase/TimeDateStamp and the bound
    import directory; sections, .reloc and exports are otherwise intact."""
    import pefile
    a, b = pefile.PE(src), pefile.PE(dst)
    delta = (base - a.OPTIONAL_HEADER.ImageBase) & 0xFFFFFFFF
    ra, rb = open(src, 'rb').read(), open(dst, 'rb').read()
    fix = set()
    bad_fix = 0
    for blk in getattr(a, 'DIRECTORY_ENTRY_BASERELOC', ()):
        for e in blk.entries:
            if e.type == 3:
                o = a.get_offset_from_rva(e.rva)
                fix.update(range(o, o + 4))
                va, vb = struct.unpack_from('<I', ra, o)[0], struct.unpack_from('<I', rb, o)[0]
                bad_fix += (va + delta) & 0xFFFFFFFF != vb
    hdr = set(range(a.OPTIONAL_HEADER.get_file_offset() + 28, a.OPTIONAL_HEADER.get_file_offset() + 32))
    hdr |= set(range(a.FILE_HEADER.get_file_offset() + 4, a.FILE_HEADER.get_file_offset() + 8))
    dd = a.OPTIONAL_HEADER.DATA_DIRECTORY
    if len(dd) > 11 and dd[11].VirtualAddress:
        o = dd[11].get_file_offset()
        hdr |= set(range(o, o + 8))
    stray = sum(1 for i in range(min(len(ra), len(rb))) if ra[i] != rb[i] and i not in fix and i not in hdr)
    secs = [s.Name.rstrip(b'\0').decode() for s in b.sections]
    exp_a = [(e.name, e.ordinal, e.address) for e in getattr(a, 'DIRECTORY_ENTRY_EXPORT', None).symbols] \
        if hasattr(a, 'DIRECTORY_ENTRY_EXPORT') else []
    exp_b = [(e.name, e.ordinal, e.address) for e in getattr(b, 'DIRECTORY_ENTRY_EXPORT', None).symbols] \
        if hasattr(b, 'DIRECTORY_ENTRY_EXPORT') else []
    nrel = sum(1 for blk in getattr(b, 'DIRECTORY_ENTRY_BASERELOC', ()) for e in blk.entries if e.type == 3)
    ok = (b.OPTIONAL_HEADER.ImageBase == base and len(ra) == len(rb) and not stray and not bad_fix
          and '.reloc' in secs and '.rdata' in secs and exp_a == exp_b and nrel == len(fix) // 4)
    return {'ok': ok, 'base': '0x%08X' % base, 'linked': '0x%08X' % a.OPTIONAL_HEADER.ImageBase,
            'size_of_image': '0x%X' % b.OPTIONAL_HEADER.SizeOfImage, 'highlow_fixups': nrel,
            'bad_fixups': bad_fix, 'stray_byte_diffs': stray, 'sections': secs, 'exports': len(exp_b)}


def setjmp_sites(read, cs, ce, iat):
    """Return addresses of every `call [__imp__setjmp3]` and call of a
    `jmp [__imp__setjmp3]` thunk in [cs, ce) (a byte scan: .text holds data a
    linear disassembly stops at)."""
    import re
    from eh32 import SETJMP_NAMES
    slots = {va for va, (_dll, n) in iat.items() if n in SETJMP_NAMES}
    if not slots:
        return set()
    tb = read(cs, ce - cs)
    out, thunks = set(), set()
    for m in re.finditer(rb'\xff[\x15\x25]', tb):
        o = m.start()
        if o + 6 <= len(tb) and struct.unpack_from('<I', tb, o + 2)[0] in slots:
            if tb[o + 1] == 0x15:
                out.add(cs + o + 6)
            else:
                thunks.add(cs + o)
    for m in re.finditer(rb'\xe8', tb):
        o = m.start()
        if o + 5 <= len(tb) and (cs + o + 5 + struct.unpack_from('<i', tb, o + 1)[0]) & 0xFFFFFFFF in thunks:
            out.add(cs + o + 5)
    return out


def build_seeds(img, mdir):
    import pefile
    from disasm32 import Disassembler, seh_entries
    from eh32 import eh_prolog_entries
    from pe_analyze import analyze_pe, build_iat_map
    pe = pefile.PE(img)
    base = pe.OPTIONAL_HEADER.ImageBase
    mm = pe.get_memory_mapped_image()
    cs, ce = text_range(pe)

    def read(va, n):
        o = va - base
        return mm[o:o + n] if 0 <= o < len(mm) else None

    def in_text(v):
        return cs <= v < ce

    seeds, st = {}, {}

    def add(kind, vas):
        n = 0
        for v in vas:
            if in_text(v):
                seeds.setdefault(v, kind)
                n += 1
        return n

    ep = base + pe.OPTIONAL_HEADER.AddressOfEntryPoint
    st['entry'] = add('entry', [ep])
    exps = [base + e.address for e in pe.DIRECTORY_ENTRY_EXPORT.symbols] if hasattr(pe, 'DIRECTORY_ENTRY_EXPORT') else []
    st['exports_total'] = len(exps)
    st['exports_in_text'] = add('export', exps)
    rtti = load_list(os.path.join(mdir, 'rtti_seeds.json'))
    st['rtti_methods'] = add('rtti', rtti)
    info = analyze_pe(img)
    iat = build_iat_map(info)
    ehp = eh_prolog_entries(read, cs, ce, iat)
    st['eh_prolog_entries'] = add('eh_prolog', ehp)

    resume = set()
    seh_entries(read, cs, ce, resume)
    # `call _setjmp3` return addresses (GIMEX's libjpeg error recovery): a
    # longjmp lands there inside the caller, so they are never entries.
    sj = setjmp_sites(read, cs, ce, iat)
    resume |= sj
    st['setjmp_returns'] = len(sj)
    tb = read(cs, ce - cs)
    rel, rd, rc = set(), 0, 0
    for blk in getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', ()):
        for e in blk.entries:
            if e.type != 3:
                continue
            loc = base + e.rva
            raw = read(loc, 4)
            if not raw or len(raw) < 4:
                continue
            t = struct.unpack('<I', raw)[0]
            if not in_text(t) or t in resume:
                continue
            if in_text(loc):
                q = loc - cs
                if q >= 1 and (tb[q - 1] == 0x68 or 0xB9 <= tb[q - 1] <= 0xBF):
                    rel.add(t)
                    rc += 1
            else:
                rel.add(t)
                rd += 1
    dis = Disassembler(open(img, 'rb').read(), info.image_base, info.sections)
    good = {t for t in rel if t in seeds or dis.probes_as_function_body(t)}
    st.update(reloc_from_data=rd, reloc_from_code_imm=rc, reloc_targets=len(rel), reloc_seeded=add('reloc', good))
    vt = load_list(os.path.join(mdir, 'vtable_seeds.json'))
    st['vtable_slots'] = len(vt)
    st['vtable_relocated'] = add('vtable', vt & rel)
    st['resume_points_excluded'] = len(resume)
    for r in resume:
        if seeds.get(r) in ('reloc', 'vtable'):
            del seeds[r]
    st['total_seeds'] = len(seeds)
    proven = {ep} | {v for v in exps if in_text(v)} | {v for v in rtti if in_text(v)} | set(ehp)
    return seeds, st, proven, (cs, ce), read


def gap_report(catalog, cs, ce, read):
    """Classify every byte of .text no catalogued function covers."""
    iv = sorted((f['address'], min(f['end'], ce)) for f in catalog['functions'] if f['end'] > f['address'])
    gaps, cur = [], cs
    for lo, hi in iv:
        if lo > cur:
            gaps.append((cur, lo))
        cur = max(cur, hi)
    if cur < ce:
        gaps.append((cur, ce))
    cls = {'padding_cc_90': 0, 'zero_fill': 0, 'pointer_tables': 0, 'other': 0}
    other = []

    def ptr(b, i):
        return i + 4 <= len(b) and cs <= struct.unpack_from('<I', b, i)[0] < ce

    for lo, hi in gaps:
        b = read(lo, hi - lo)
        i, unexplained = 0, 0
        while i < len(b):
            if ptr(b, i) and ptr(b, i + 4):
                while ptr(b, i):
                    cls['pointer_tables'] += 4
                    i += 4
                while i < len(b) and b[i] < 0x40 and not ptr(b, i):
                    cls['pointer_tables'] += 1
                    i += 1
            elif b[i] in (0xCC, 0x90):
                cls['padding_cc_90'] += 1
                i += 1
            elif b[i] == 0:
                cls['zero_fill'] += 1
                i += 1
            else:
                cls['other'] += 1
                unexplained += 1
                i += 1
        if unexplained:
            other.append((lo, hi))
    other.sort(key=lambda g: g[0] - g[1])
    return gaps, cls, other


# Never on an MSVC 6.0 user-mode straight-line path: an entry that reaches one
# before its first ret/jmp is data decoded as code.
NOT_MSVC = {'into', 'bound', 'arpl', 'aaa', 'aas', 'daa', 'das', 'aam', 'aad', 'insb', 'insw', 'insd',
            'outsb', 'outsw', 'outsd', 'in', 'out', 'iretd', 'iret', 'cli', 'sti', 'hlt', 'lcall', 'ljmp',
            'retf', 'sidt', 'sgdt', 'lidt', 'lgdt', 'lmsw', 'salc', 'icebp', 'int1', 'ud0', 'vmmcall'}
NOT_MSVC_OPS = {'push cs', 'push ss', 'push ds', 'push es', 'pop es', 'pop ss', 'pop ds'}


def drop_garbage(cat, read, proven):
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    gone = set()
    for f in cat['functions']:
        a = f['address']
        if a in proven:
            continue
        for _, _, m, op in md.disasm_lite(bytes(read(a, 96) or b''), a, 32):
            if m in NOT_MSVC or ('%s %s' % (m, op)) in NOT_MSVC_OPS:
                gone.add(a)
                break
            if m in ('ret', 'jmp', 'int3'):
                break
    cat['functions'] = [f for f in cat['functions'] if f['address'] not in gone]
    cat['stats']['functions'] = len(cat['functions'])
    cat['stats']['dropped_not_msvc_code'] = len(gone)
    return sorted(gone)


def catalog_one(job):
    name, img, cat_dir = job
    t = time.time()
    mdir = os.path.join(cat_dir, name)
    os.makedirs(mdir, exist_ok=True)
    o = lambda n: os.path.join(mdir, n)  # noqa: E731
    run([PY, os.path.join(PCR, 'cpp', 'rtti.py'), img, '-o', o('rtti.json'), '--seeds', o('rtti_seeds.json')],
        o('rtti.txt'))
    run([PY, os.path.join(PCR, 'cpp', 'vtable_scan.py'), img, '-o', o('vtables.json'),
         '--seeds', o('vtable_seeds.json')], o('vtables.txt'))
    seeds, st, proven, (cs, ce), read = build_seeds(img, mdir)
    seeds_path = os.path.join(cat_dir, name + '.seeds.json')
    with open(seeds_path, 'w') as f:
        json.dump(['0x%08X' % a for a in sorted(seeds)], f)
    cat_path = os.path.join(cat_dir, name + '.functions.json')
    run([PY, os.path.join(PCR, 'disasm', 'disasm32.py'), img, '--seed-functions', seeds_path, '-o', cat_path],
        o('disasm32.txt'))
    cat = json.load(open(cat_path))
    dropped = drop_garbage(cat, read, proven)
    with open(cat_path, 'w') as f:
        json.dump(cat, f)
    gaps, cls, other = gap_report(cat, cs, ce, read)
    code = ce - cs
    covered = code - sum(hi - lo for lo, hi in gaps)
    kinds = {}
    for fn in cat['functions']:
        k = fn.get('entry_kind', 'start')
        kinds[k] = kinds.get(k, 0) + 1
    return name, {
        'text': ['0x%08X' % cs, '0x%08X' % ce], 'text_bytes': code, 'functions': len(cat['functions']),
        'entry_kinds': kinds, 'dropped_not_msvc': len(dropped), 'covered_bytes': covered,
        'coverage_pct': round(100.0 * covered / code, 3), 'gap_bytes': cls,
        'accounted_pct': round(100.0 * (covered + cls['padding_cc_90'] + cls['zero_fill']
                                        + cls['pointer_tables']) / code, 3),
        'unexplained_gaps_top': [['0x%08X' % lo, hi - lo] for lo, hi in other[:10]],
        'seeds': st, 'wall_s': round(time.time() - t, 1)}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--game', default=os.path.join(ROOT, 'work', 'game', 'Apps'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'work', 'lifted'))
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
    ap.add_argument('--only', nargs='*', help='catalog only these modules (the rebase always runs)')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    step_rebase(a.game, a.out)
    cat_dir = os.path.join(a.out, 'catalogs')
    os.makedirs(cat_dir, exist_ok=True)
    mods = [n for n in lifted_order() if not a.only or n in a.only]
    # the biggest first: they bound the wall time
    mods.sort(key=lambda n: -os.path.getsize(os.path.join(a.out, 'pe', n)))
    rep_path = os.path.join(a.out, 'catalog_report.json')
    report = json.load(open(rep_path)) if a.only and os.path.exists(rep_path) else {}
    t = time.time()
    with cf.ProcessPoolExecutor(a.jobs) as ex:
        for name, r in ex.map(catalog_one, [(n, os.path.join(a.out, 'pe', n), cat_dir) for n in mods]):
            report[name] = r
            print('[catalog] %-16s %6d functions  .text %7d B  coverage %.3f%%  seeds %d (eh_prolog %d)  %.0fs'
                  % (name, r['functions'], r['text_bytes'], r['coverage_pct'], r['seeds']['total_seeds'],
                     r['seeds']['eh_prolog_entries'], r['wall_s']), flush=True)
    report = {n: report[n] for n in lifted_order() if n in report}
    with open(rep_path, 'w') as f:
        json.dump(report, f, indent=1)
    tb = sum(r['text_bytes'] for r in report.values())
    cb = sum(r['covered_bytes'] for r in report.values())
    print('[catalog] %d modules, %d functions, .text %d B, catalog coverage %.3f%%, %.0fs'
          % (len(report), sum(r['functions'] for r in report.values()), tb, 100.0 * cb / tb, time.time() - t))


if __name__ == '__main__':
    main()
