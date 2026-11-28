#!/usr/bin/env python3
"""Verify the SC3U lift: every shard compiles for arm64, and sampled functions
of five representative modules match the original x86 under Unicorn
(pcrecomp difftest.py).

    PY=/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/.venv/bin/python
    $PY tools/verify_lift.py [--gen work/lifted] [--jobs N] [--sample 80] [--cases 64]
                             [--seed 1] [--modules ...] [--skip-compile] [--skip-difftest]

1. Compile: every <mod>/recomp_NNNN.c of the 31 modules and recomp_dispatch.c
   -> work/lifted/objs/<mod>/*.o with `clang -arch arm64 -O1 -c -DRECOMP_X87_RING
   -DRECOMP_MEM_BASE=0x100000000000ull -I runtime/recomp32 -I runtime/win32hle`
   plus the generated-code ABI the host links them with (RECOMP_GENERATED_CODE,
   RECOMP_LOCAL_REGS, RECOMP_X87_LOCAL, -fwrapv, -fno-strict-aliasing,
   -ffp-contract=off), in a ProcessPoolExecutor. Any error fails the step.

2. Difftest: per module, sample functions by kind -- leaf (no calls),
   branch, arith, x87 -- deterministically from --seed, and run each body and
   the original bytes from the same inputs (difftest.uc_function vs
   build_harness/run_harness). A differing field the lifter's model accepts
   (known_field) is counted, not failed. UNIMPLEMENTED bodies, alias stubs,
   EH landing-pad bodies and entries inside another body's instruction are not
   sampled.

Writes work/lifted/verify_report.json; exits non-zero on any compile error or
unexpected divergence.
"""
import argparse
import concurrent.futures as cf
import json
import os
import random
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCR = os.path.join(ROOT, 'third_party', 'pcrecomp')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from run_catalog import lifted_order  # noqa: E402

CFLAGS = ['-arch', 'arm64', '-O1', '-c', '-DRECOMP_X87_RING', '-DRECOMP_MEM_BASE=0x100000000000ull',
          '-I', os.path.join(PCR, 'runtime', 'recomp32'), '-I', os.path.join(PCR, 'runtime', 'win32hle'),
          '-DRECOMP_GENERATED_CODE', '-DRECOMP_LOCAL_REGS', '-DRECOMP_X87_LOCAL',
          '-g0', '-fwrapv', '-fno-strict-aliasing', '-ffp-contract=off']
DIFF_MODULES = ('SC3U.exe', 'MSVCRT.DLL', 'GZServiceD.dll', 'GZGraphicD.dll', 'SIMCITY.DLL')
SHARD = re.compile(r'recomp_\d{4}\.c')


def compile_one(job):
    src, obj, inc = job
    t = time.time()
    r = subprocess.run(['clang'] + CFLAGS + ['-I', inc, src, '-o', obj], capture_output=True, text=True)
    errs = len(re.findall(r': error:', r.stderr))
    warns = len(re.findall(r': warning:', r.stderr))
    return (os.path.relpath(src, inc), r.returncode, errs, warns, time.time() - t,
            r.stderr[-2000:] if r.returncode else '')


def step_compile(gen, jobs):
    objdir = os.path.join(gen, 'objs')
    jobs_l = []
    for m in lifted_order():
        os.makedirs(os.path.join(objdir, m), exist_ok=True)
        for f in sorted(os.listdir(os.path.join(gen, m))):
            if SHARD.fullmatch(f):
                jobs_l.append((os.path.join(gen, m, f), os.path.join(objdir, m, f[:-2] + '.o'), gen))
    jobs_l.append((os.path.join(gen, 'recomp_dispatch.c'), os.path.join(objdir, 'recomp_dispatch.o'), gen))
    jobs_l.sort(key=lambda j: -os.path.getsize(j[0]))       # the biggest bound the wall time
    res, t = [], time.time()
    with cf.ProcessPoolExecutor(jobs) as ex:
        for k, r in enumerate(ex.map(compile_one, jobs_l)):
            res.append(r)
            if r[1]:
                print('[compile] FAIL %s (%d errors)\n%s' % (r[0], r[2], r[5]), flush=True)
            if (k + 1) % 50 == 0 or k + 1 == len(jobs_l):
                print('[compile] %d/%d (%.0fs)' % (k + 1, len(jobs_l), time.time() - t), flush=True)
    out = {'files': len(res), 'ok': sum(1 for r in res if r[1] == 0), 'failed': [r[0] for r in res if r[1]],
           'errors': sum(r[2] for r in res), 'warnings': sum(r[3] for r in res), 'cflags': CFLAGS,
           'wall_s': round(time.time() - t, 1),
           'slowest': sorted(((r[0], round(r[4], 1)) for r in res), key=lambda x: -x[1])[:5]}
    print('[compile] %d/%d files compiled, %d errors, %d warnings, %.0fs'
          % (out['ok'], out['files'], out['errors'], out['warnings'], out['wall_s']), flush=True)
    return out


def bodies(d):
    out = {}
    for f in sorted(os.listdir(d)):
        if SHARD.fullmatch(f):
            for m in re.finditer(r'^void sub_([0-9A-F]{8})\(void\) \{\n.*?^\}\n', open(os.path.join(d, f)).read(),
                                 re.M | re.S):
                out[int(m.group(1), 16)] = m.group(0)
    return out


def kind(body):
    n = len(re.findall(r'/\* 0x[0-9A-F]{8}: ', body))
    calls = 'RECOMP_CALL' in body or 'RECOMP_ICALL' in body
    if 'xmm' in body or 'XMM' in body:
        k = 'sse'
    elif '_ST(' in body or 'fp_push' in body:
        k = 'x87'
    elif not calls:
        k = 'leaf'
    else:
        k = 'branch' if 'goto' in body else 'arith'
    return k, n


# Divergences the lifter's model accepts (staghorn tools/verify_lift.py has
# the history of each): unmodelled x87 status bits, flags the ISA leaves
# undefined, #DE (a lifted divide by zero yields 0 by design), an entry running
# into int3 padding, harness x87 stack inputs, fist saturation on arm64, the
# arm64 default-NaN sign, and segment selector values.
X87_CMP = re.compile(r'/\* 0x[0-9A-F]{8}: (?:fu?comi?p{0,2}|ficomp?|ftst|fxam) ')
X87_CTRL = {'fnstcw', 'fstcw', 'fldcw', 'fnclex', 'fclex', 'fwait', 'wait', 'finit', 'fninit', 'fnstsw', 'fstsw'}
X87_PUSH = ('fld', 'fild', 'fbld')
SHIFT_N = re.compile(r'/\* 0x[0-9A-F]{8}: (?:ro[lr]|sh[lr]|sar|sal|shld|shrd|rc[lr]) [^*]*, '
                     r'(?:cl|0x[0-9a-f]+|[2-9]|[1-3][0-9]) \*/')


X87_INSN = re.compile(r'/\* 0x[0-9A-F]{8}: (f\w+)([^*]*)\*/')
X87_POP2 = {'fcompp', 'fucompp'}


def x87_need(body):
    """Stack slots the body reads that it did not push first, in text order
    (branches ignored): more than the harness case's depth reads an empty
    slot, which the CPU and the lift model differently."""
    d = need = 0
    for m in X87_INSN.finditer(body):
        op, args = m.group(1), m.group(2)
        if op in X87_CTRL:
            continue
        if op.startswith(X87_PUSH) and 'st(' not in args:
            d += 1
            continue
        k = max([int(x) for x in re.findall(r'st\((\d)\)', args)] + [0])
        if op.startswith(X87_PUSH):                  # fld st(k) reads, then pushes
            need = max(need, k + 1 - d)
            d += 1
            continue
        need = max(need, k + 1 - d)
        d -= 2 if op in X87_POP2 else 1 if op.endswith('p') and op not in ('fxch',) else 0
        d = max(d, 0)
    return need


def known_field(body, name, lifted, cpu, depth=0):
    if x87_need(body) > depth:
        return 'x87 read below the harness input stack (empty slot)'
    if 'fnstsw' in body and re.search(r': and (?:eax|ax), 0x3800 \*/', body) and depth:
        return 'x87 status word TOP field not modelled (branch on fnstsw & 0x3800)'
    # an entry inside an epilogue (leave / add esp, N) returns through a
    # random stack word on the CPU; a lifted ret is a host return
    if name == 'stop' and lifted == 'ret' and re.fullmatch(r'[0-9A-F]{8}', cpu) \
            and re.search(r': (?:leave|add esp, |pop ebp|mov esp, )', body):
        return 'ret through a stack word the entry did not push (lifted ret is a host return)'
    if name == 'stop' and cpu == 'int 0':
        return '#DE not raised (lifted divide by zero yields 0)'
    if name == 'stop' and cpu == 'int 3':
        return 'entry runs into int3 padding'
    if depth == 1 and (name.startswith('st(') or name == 'x87 depth'):
        return 'x87 stack overflow from the pre-pushed input'
    if 'fp_st0_to_i' in body and (name in ('eax', 'ecx', 'edx', 'ebx', 'esi', 'edi', 'ebp') or name.startswith('[')):
        return 'fist of NaN/out-of-range: arm64 saturates, x86 stores integer indefinite'
    try:
        x, y = int(lifted.replace('-', '0'), 16), int(cpu.replace('-', '0'), 16)
    except ValueError:
        return None
    if 'fnstsw' in body and name.startswith('[') and len(lifted) == 8:
        # a memory word is shown byte by byte in address order
        x = int.from_bytes(bytes.fromhex(lifted.replace('-', '0')), 'little')
        y = int.from_bytes(bytes.fromhex(cpu.replace('-', '0')), 'little')
    if 'fnstsw' in body and (name == 'eax' or name.startswith('[')):
        mask = 0x3800 if X87_CMP.search(body) else 0x7F00 | 0x3F
        if not (x ^ y) & ~(mask | mask << 16) and not (name == 'eax' and (x ^ y) >> 16):
            return 'x87 status word TOP/exception/C-bits'
    if name == 'OF' and SHIFT_N.search(body):
        return 'OF undefined after a multi-bit shift/rotate'
    if name in ('SF', 'ZF') and re.search(r': i?mul ', body):
        return 'SF/ZF undefined after mul/imul'
    if name.startswith('[') and re.search(r': mov word ptr \[[^]]*\], [cdefgs]s \*/', body):
        return 'segment selector values (harness)'
    if name.startswith('[') and len(lifted) == 8 and lifted[:6] == cpu[:6] and \
            {lifted[6:], cpu[6:]} <= {'7F', 'FF', '--'} and lifted[6:] != cpu[6:]:
        return 'arm64 default-NaN sign'
    return None


_DT = {}


def _dt_init(gen, mods, cases, seed):
    sys.path.insert(0, os.path.join(PCR, 'tools', 'lift'))
    import difftest as dt
    _DT.update(dt=dt, cases=dt.fn_cases(seed, cases), funcs_h=os.path.abspath(os.path.join(gen, 'recomp_funcs.h')),
               img={m: dt.pe_image(os.path.join(gen, 'pe', m)) for m in mods})


def _dt_one(job):
    """(module, va, cases matching, cases with only known divergences, unexpected cases, first unexpected, kinds)."""
    import contextlib
    import io
    import shutil
    import tempfile
    mod, va, body = job
    dt = _DT['dt']
    base, img = _DT['img'][mod]
    name = 'sub_%08X' % va
    work = tempfile.mkdtemp(prefix='sc3k-dt-')
    try:
        insns = dt.body_insns(body)
        real = [dt.uc_function(base, img, va, insns, c) for c in _DT['cases']]
        with contextlib.redirect_stdout(io.StringIO()):
            exe = dt.build_harness(body, name, work, ['RECOMP_LOCAL_REGS'], _DT['funcs_h'], base, len(img))
            got = dt.run_harness(exe, work, img, _DT['cases'], [r['stop'] in ('fault', 'hang') for r in real])
        ok = known = bad = 0
        first, kinds = None, {}
        for i, r in enumerate(real):
            fields = dt.fn_diff(got.get(i, {'stop': 'missing'}), r)
            if not fields:
                ok += 1
                continue
            unexpected = []
            for f in fields:
                k = known_field(body, *f, depth=_DT['cases'][i]['depth'])
                if k:
                    kinds[k] = kinds.get(k, 0) + 1
                else:
                    unexpected.append(f)
            if unexpected and alone_ok(dt, exe, work, img, base, va, insns, _DT['cases'][i]):
                # difftest's harness keeps g_fpu_cw across cases (an earlier
                # case's fldcw); Unicorn starts each case at 0x027F
                k = 'harness state carried from an earlier case (the case passes alone)'
                kinds[k] = kinds.get(k, 0) + 1
                unexpected = []
            if unexpected:
                bad += 1
                first = first or (i, unexpected[:6])
            else:
                known += 1
        return mod, va, ok, known, bad, first, kinds
    except BaseException as e:      # a harness that does not build is a failure, reported
        return mod, va, 0, 0, -1, str(e)[-500:], {}
    finally:
        shutil.rmtree(work, ignore_errors=True)


def alone_ok(dt, exe, work, img, base, va, insns, case):
    import contextlib
    import io
    real = dt.uc_function(base, img, va, insns, case)
    with contextlib.redirect_stdout(io.StringIO()):
        got = dt.run_harness(exe, work, img, [case], [real['stop'] in ('fault', 'hang')])
    return not dt.fn_diff(got.get(0, {'stop': 'missing'}), real)


def interior_entries(img_path, allb):
    """Entries that begin inside an instruction another body decodes: scan
    artifacts nothing dispatches to."""
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    import pefile
    pe = pefile.PE(img_path, fast_load=True)
    img, base = pe.get_memory_mapped_image(), pe.OPTIONAL_HEADER.ImageBase
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    inner = set()
    for b in allb.values():
        for m in re.finditer(r'/\* 0x([0-9A-F]{8}): ', b):
            a = int(m.group(1), 16)
            ins = next(md.disasm_lite(bytes(img[a - base:a - base + 16]), a, 1), None)
            if ins:
                inner.update(range(a + 1, a + ins[1]))
    return {va for va in allb if va in inner}


def step_difftest(gen, mods, n_sample, cases, seed, jobs):
    share = {'leaf': .4, 'branch': .3, 'arith': .1, 'x87': .2}
    rng = random.Random(seed)
    picks, excluded = [], {}
    allb = {}
    for m in mods:
        b = bodies(os.path.join(gen, m))
        mid = interior_entries(os.path.join(gen, 'pe', m), b)
        pools = {}
        unimpl = 0
        for va, body in b.items():
            if 'UNIMPLEMENTED' in body:
                unimpl += 1
                continue
            if va in mid or 'RECOMP_EH_' in body or 'g_alias_entry = ' in body:
                continue
            k, n = kind(body)
            if 3 <= n <= 400:
                pools.setdefault(k, []).append(va)
        excluded[m] = {'unimplemented': unimpl, 'mid_instruction_entries': len(mid)}
        for k, frac in share.items():
            pool = sorted(pools.get(k, []))
            picks += [(m, k, va) for va in rng.sample(pool, min(len(pool), int(round(n_sample * frac))))]
        allb[m] = b
    print('[difftest] sample %d functions over %s' % (len(picks), ', '.join(mods)), flush=True)
    t, res = time.time(), {}
    kind_of = {(m, va): k for m, k, va in picks}
    with cf.ProcessPoolExecutor(jobs, initializer=_dt_init, initargs=(gen, mods, cases, seed)) as ex:
        for k, r in enumerate(ex.map(_dt_one, [(m, va, allb[m][va]) for m, _, va in sorted(picks)], chunksize=2)):
            res[(r[0], r[1])] = r
            if r[4]:
                print('[difftest] DIFF %s sub_%08X (%s): %s' % (r[0], r[1], kind_of[(r[0], r[1])], r[5]), flush=True)
            if (k + 1) % 50 == 0:
                print('[difftest] %d/%d (%.0fs)' % (k + 1, len(picks), time.time() - t), flush=True)
    per_mod, known_kinds = {}, {}
    for (m, va), r in res.items():
        d = per_mod.setdefault(m, {'sampled': 0, 'pass': 0, 'known_only': 0, 'unexpected': 0, 'by_kind': {}})
        verdict = 'unexpected' if r[4] else 'known_only' if r[3] else 'pass'
        d['sampled'] += 1
        d[verdict] += 1
        bk = d['by_kind'].setdefault(kind_of[(m, va)], {'pass': 0, 'known_only': 0, 'unexpected': 0})
        bk[verdict] += 1
        for kk, n in r[6].items():
            known_kinds[kk] = known_kinds.get(kk, 0) + n
    for m in per_mod:
        per_mod[m]['excluded'] = excluded[m]
    unexpected = sorted(k for k, r in res.items() if r[4])
    out = {'modules': {m: per_mod.get(m, {}) for m in mods}, 'sampled': len(res),
           'passed': sum(1 for r in res.values() if not r[4]),
           'exact_all_cases': sum(1 for r in res.values() if not r[3] and not r[4]),
           'known_divergence_only': sum(1 for r in res.values() if r[3] and not r[4]),
           'failures': len(unexpected),
           'unexpected_functions': {'%s:%08X' % k: str(res[k][5]) for k in unexpected},
           'known_divergence_fields': known_kinds, 'cases_per_function': cases, 'seed': seed,
           'cases_total': len(res) * cases, 'cases_exact': sum(r[2] for r in res.values()),
           'wall_s': round(time.time() - t, 1)}
    print('[difftest] %d functions x %d cases: %d pass (%d exact on every case, %d known divergences only), '
          '%d failures; %d/%d cases exact; %.0fs'
          % (len(res), cases, out['passed'], out['exact_all_cases'], out['known_divergence_only'], len(unexpected),
             out['cases_exact'], out['cases_total'], out['wall_s']), flush=True)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--gen', default=os.path.join(ROOT, 'work', 'lifted'))
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
    ap.add_argument('--sample', type=int, default=80, help='functions per module')
    ap.add_argument('--cases', type=int, default=64)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--modules', nargs='*', default=list(DIFF_MODULES))
    ap.add_argument('--skip-compile', action='store_true')
    ap.add_argument('--skip-difftest', action='store_true')
    a = ap.parse_args()
    rep_path = os.path.join(a.gen, 'verify_report.json')
    report = json.load(open(rep_path)) if os.path.exists(rep_path) else {}
    if not a.skip_compile:
        report['compile'] = step_compile(a.gen, a.jobs)
    if not a.skip_difftest:
        report['difftest'] = step_difftest(a.gen, a.modules, a.sample, a.cases, a.seed, a.jobs)
    with open(rep_path, 'w') as f:
        json.dump(report, f, indent=1)
    bad = (report.get('compile', {}).get('errors', 0) or report.get('compile', {}).get('failed')
           or report.get('difftest', {}).get('failures', 0))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
