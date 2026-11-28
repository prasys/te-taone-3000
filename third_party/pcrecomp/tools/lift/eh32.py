"""Where a lifted x86-32 function resumes after one of its catch blocks.

The runtime half is runtime/native32/eh32.c, which has the whole scheme. A
guest throw that a function catches ends with the catch funclet returning an
address *inside that function* (`mov eax, offset $L; ret`), and execution
continues there with the frame's ebp and saved esp. Lifted, that address must
be a label the function's local dispatch can reach, and the function needs a
landing pad for the runtime to longjmp to. This module finds both from the
same data MSVC's __CxxFrameHandler reads:

    push ebp; mov ebp, esp; push -1; push offset handler
    mov eax, fs:[0]; push eax; mov fs:[0], esp       <- installs the frame
    handler:  mov eax, offset FuncInfo; jmp __CxxFrameHandler
    FuncInfo: magic 0x1993052x, maxState, pUnwindMap, nTryBlocks, pTryBlockMap
    TryBlockMapEntry: tryLow, tryHigh, catchHigh, nCatches, pHandlerArray
    HandlerType: adjectives, pType, dispCatchObj, addressOfHandler

The frame's handlers put ebp at record + 12. With `push ebp; mov ebp, esp`
first that is the function's own ebp (entry esp - 4); a frame-pointer-omitted
function (`push -1; push handler; mov eax, fs:[0]` at entry, how VC6 /O2
builds most of them) has it at entry esp itself. frame() works out which by
counting the prologue's pushes, and the runtime matches a landing pad by it.

__try/__except frames (_except_handler3) are found the same way:

    push ebp; mov ebp, esp; push -1; push offset scopetable
    push offset __except_handler3; mov eax, fs:[0]; push eax; mov fs:[0], esp
    scopetable[i]: enclosing level, filter, handler (12 bytes)

and _except_handler3 enters an __except block (filter != 0) by calling its
handler address with ebp = record + 16. Those addresses are the resume
points. The filters and __finally blocks are called and return, so they are
ordinary entries (disasm32.eh_entries); an __except block must NOT be a
dispatch entry, or the call would run it as a function of its own.
"""
import struct

EH_MAGICS = (0x19930520, 0x19930521, 0x19930522)
PROLOGUE_WINDOW = 12     # instructions: the frame is installed right at entry
FUNCLET_WINDOW = 0x800   # bytes of a catch funclet scanned for its returns
# __SEH_prolog: push handler (5 bytes, any); mov eax, fs:[0]; push eax; mov eax, [esp+10h];
# mov [esp+10h], ebp; lea ebp, [esp+10h] (disasm32.seh_entries looks for the same)
SEH_PROLOG = bytes.fromhex('6800000000' '64a100000000' '50' '8b442410' '896c2410' '8d6c2410')
STUB_WINDOW = 40         # bytes of a handler stub searched for its FuncInfo
# MSVC 2010 (VC8+) shared prologues, matched on their first bytes:
#   __SEH_prolog4[_GS]: push _except_handler4; push fs:[0]; mov eax, [esp+10h];
#                       mov [esp+10h], ebp; lea ebp, [esp+10h]; sub esp, eax
#   __EH_prolog3[_GS|_catch|_catch_GS]: push eax; push fs:[0]; lea eax, [esp+0Ch];
#                       sub esp, [esp+0Ch]
# Both leave the handlers' ebp at entry esp - 4 (RECOMP_EH_FRAME off 4).
SEH_PROLOG4 = bytes.fromhex('64ff3500000000' '8b442410' '896c2410' '8d6c2410' '2be0')   # after the push imm32
EH_PROLOG3 = bytes.fromhex('50' '64ff3500000000' '8d44240c' '2b64240c')
EH4_TOP = 0xFFFFFFFE
# MSVC 6.0 C++ frames: `mov eax, offset handler; call __EH_prolog` at entry, the
# call reaching MSVCRT's _EH_prolog through a `jmp [__imp__EH_prolog]` thunk, a
# `call [__imp__EH_prolog]`, or a static copy of its body (MSVCRT's own).
# _EH_prolog leaves ebp at entry esp - 4 (RECOMP_EH_FRAME off 4).
EH_PROLOG_VC6 = bytes.fromhex('6aff50' '64a100000000' '50' '8b44240c' '64892500000000'
                              '896c240c' '8d6c240c' '50c3')
EH_PROLOG_NAMES = ('_EH_prolog',)
PROLOGUE_WINDOW_VC8 = 24 # VC8+: the /GS cookie and callee saves sit between push fs:[0] and mov fs:[0]


def funcinfo(read, handler):
    """FuncInfo VA a C++ EH handler stub names, or None. The stub is
    `mov eax, FuncInfo; jmp __CxxFrameHandler`, after a /GS cookie check in
    VC8 and later (so the mov is searched for in its first bytes)."""
    h = read(handler, STUB_WINDOW + 7) or b''
    for k in range(min(len(h) - 6, STUB_WINDOW)):
        if h[k] == 0xB8 and (h[k + 5] == 0xE9 or h[k + 5:k + 7] == bytes((0xFF, 0x25))):
            fi = struct.unpack_from('<I', h, k + 1)[0]
            m = read(fi, 4)
            if m and len(m) == 4 and struct.unpack('<I', m)[0] in EH_MAGICS:
                return fi
    return None


def catch_funclets(read, fi):
    """Every catch funclet VA a FuncInfo names."""
    ntry, tries = struct.unpack('<II', read(fi + 12, 8))
    out = []
    for t in range(min(ntry, 4096)):
        _lo, _hi, _chi, ncatch, handlers = struct.unpack('<5I', read(tries + 20 * t, 20))
        for c in range(min(ncatch, 256)):
            out.append(struct.unpack('<I', read(handlers + 16 * c + 12, 4))[0])
    return out


def funclet_returns(md, read, va):
    """Addresses a catch funclet returns (`mov eax, imm32` just before `ret`)."""
    code = read(va, FUNCLET_WINDOW) or b''
    out, prev = set(), None
    for ins in md.disasm(code, va):
        if ins.mnemonic == 'ret' and prev is not None:
            out.add(prev)
        prev = None
        if ins.mnemonic == 'mov' and ins.op_str.startswith('eax, 0x'):
            prev = int(ins.op_str[5:], 16)
        if ins.mnemonic == 'int3':
            break
    return out


def _int(text):
    try:
        return int(text, 0)
    except ValueError:
        return None


def scope_table(read, table, levels):
    """(filter, handler) for each of a scope table's first `levels` entries.
    An _except_handler4 (VC8+) table opens with a 16-byte cookie header
    (GSCookieOffset, GSCookieXOROffset, EHCookieOffset, EHCookieXOROffset) and
    its outermost level encloses -2, not -1."""
    raw = read(table + 16, 4)
    if raw and len(raw) == 4 and struct.unpack('<I', raw)[0] == EH4_TOP:
        table += 16
    out = []
    for k in range(min(levels, 256)):
        raw = read(table + 12 * k, 12)
        if not raw or len(raw) < 12:
            break
        enclosing, flt, handler = struct.unpack('<3I', raw)
        if not (enclosing in (0xFFFFFFFF, EH4_TOP) or enclosing < k) or not handler:
            break                       # past the table (disasm32.seh_entries' rule)
        out.append((flt, handler))
    return out


def try_levels(insns):
    """1 + the highest __try level the body sets (`mov [ebp-4], N`)."""
    top = -1
    for ins in insns:
        if ins.mnemonic == 'mov' and ins.op_str.startswith('dword ptr [ebp - 4], '):
            n = _int(ins.op_str.rsplit(', ', 1)[1])
            if n is not None and 0 <= n < 0x10000:
                top = max(top, n)
    return top + 1


def _cxx_frame(md, read, handler, off):
    fi = funcinfo(read, handler)
    if fi is None:
        return None
    out = set()
    for f in catch_funclets(read, fi):
        out |= funclet_returns(md, read, f)
    return out, off


def _iat_name(iat_map, va):
    v = (iat_map or {}).get(va)
    return v[1] if v else None


def is_eh_prolog(read, tgt, iat_map=None):
    """True if a call to `tgt` is a call of VC6's _EH_prolog."""
    body = read(tgt, len(EH_PROLOG_VC6)) or b''
    if body == EH_PROLOG_VC6:
        return True
    if body[:2] == b'\xff\x25' and len(body) >= 6:
        return _iat_name(iat_map, struct.unpack_from('<I', body, 2)[0]) in EH_PROLOG_NAMES
    return False


def call_target(ins, iat_map=None):
    """(direct target, None) or (None, IAT name) for a call/jmp instruction."""
    op = ins.op_str
    if op.startswith('dword ptr [0x') and op.endswith(']'):
        return None, _iat_name(iat_map, _int(op[11:-1]))
    return _int(op), None


def eh_prolog_entries(read, cs, ce, iat_map=None):
    """Every `mov eax, offset handler; call _EH_prolog` in [cs, ce) whose handler
    names a FuncInfo: VC6 puts it at a function's entry, and a function only
    reached through a pointer the scans miss (or never reached: COMDAT residue)
    is found by nothing else."""
    code = read(cs, ce - cs) or b''
    out = []
    i = code.find(b'\xb8')
    while 0 <= i <= len(code) - 11:
        va = cs + i
        handler = struct.unpack_from('<I', code, i + 1)[0]
        op = code[i + 5]
        hit = False
        if op == 0xE8:
            hit = is_eh_prolog(read, (va + 10 + struct.unpack_from('<i', code, i + 6)[0]) & 0xFFFFFFFF, iat_map)
        elif op == 0xFF and code[i + 6] == 0x15:
            hit = _iat_name(iat_map, struct.unpack_from('<I', code, i + 7)[0]) in EH_PROLOG_NAMES
        if hit and funcinfo(read, handler) is not None:
            out.append(va)
        i = code.find(b'\xb8', i + 1)
    return out


SETJMP_NAMES = ('_setjmp3', '_setjmp')


def setjmp_returns(read, insns, iat_map=None):
    """Return addresses of the body's `call _setjmp3`: a guest longjmp resumes
    there (a landing pad, like a catch's continuation)."""
    out = set()
    for ins in insns:
        if ins.mnemonic != 'call':
            continue
        tgt, name = call_target(ins, iat_map)
        if name is None and tgt is not None:
            b = read(tgt, 6) or b''
            if b[:2] == b'\xff\x25' and len(b) == 6:
                name = _iat_name(iat_map, struct.unpack_from('<I', b, 2)[0])
        if name in SETJMP_NAMES:
            out.add(ins.address + ins.size)
    return out


def frame(md, read, insns, iat_map=None):
    """None if the function installs no MSVC EH frame in its prologue; else
    (resume points, off): the addresses inside it that a handler continues
    at, and entry esp minus the ebp its handlers use (RECOMP_EH_FRAME)."""
    if len(insns) >= 2 and insns[0].mnemonic == 'mov' and insns[0].op_str.startswith('eax, ') \
            and insns[1].mnemonic == 'call':
        handler = _int(insns[0].op_str[5:])
        tgt, name = call_target(insns[1], iat_map)
        if handler is not None and (name in EH_PROLOG_NAMES or
                                    (tgt is not None and is_eh_prolog(read, tgt, iat_map))):
            return _cxx_frame(md, read, handler, 4)
    # XP's ntdll/kernel32/netapi32: `push locals; push scopetable; call __SEH_prolog`,
    # which builds the same record (ebp = entry esp - 4, like `push ebp; mov ebp, esp`)
    # VC8+ (MSVC 2010's CRT and /O2 code): `push locals; push scopetable; call
    # __SEH_prolog4`, the same with an _except_handler4 table.
    if len(insns) >= 3 and [i.mnemonic for i in insns[:3]] == ['push', 'push', 'call']:
        table, tgt = _int(insns[1].op_str), _int(insns[2].op_str)
        if table is not None and tgt is not None:
            body = read(tgt, 32) or b''
            if body[5:5 + len(SEH_PROLOG) - 5] == SEH_PROLOG[5:] or \
                    (body[:1] == b'\x68' and body[5:5 + len(SEH_PROLOG4)] == SEH_PROLOG4):
                out = {h for flt, h in scope_table(read, table, max(try_levels(insns), 64)) if flt}
                return (out, 4) if out else None
    # VC8+ C++: `push locals; mov eax, offset handler; call __EH_prolog3*`
    if len(insns) >= 3 and [i.mnemonic for i in insns[:3]] == ['push', 'mov', 'call'] \
            and insns[1].op_str.startswith('eax, '):
        handler, tgt = _int(insns[1].op_str[5:]), _int(insns[2].op_str)
        if handler is not None and tgt is not None and (read(tgt, len(EH_PROLOG3)) or b'') == EH_PROLOG3:
            return _cxx_frame(md, read, handler, 4)
    depth, imms = 0, []      # bytes pushed since entry; immediates pushed
    rec = None               # depth at the push of the old fs:[0] (the record)
    fs_eax = False
    for n, ins in enumerate(insns[:PROLOGUE_WINDOW_VC8]):
        m, op = ins.mnemonic, ins.op_str
        if rec is None:
            if n >= PROLOGUE_WINDOW:
                return None
            if m == 'push':
                depth += 4
                if op == 'dword ptr fs:[0]' or (op == 'eax' and fs_eax):
                    rec = depth
                    continue
                if _int(op) is not None:
                    imms.append(_int(op) & 0xFFFFFFFF)
                fs_eax = False
            elif m == 'mov' and op == 'eax, dword ptr fs:[0]':
                fs_eax = True
            elif m == 'mov' and op == 'dword ptr fs:[0], esp':
                rec = depth          # VC6: the record is what esp points at
                break
            elif not (m == 'mov' and op == 'ebp, esp'):
                return None
        else:
            # VC8+: callee saves, the /GS cookie, `lea eax, [ebp-0Ch]`, then
            # `mov fs:[0], eax`. Anything that leaves the block is not a prologue.
            if m.startswith('j') or m in ('call', 'ret', 'retn'):
                return None
            if m == 'mov' and op.startswith('dword ptr fs:[0], '):
                break
    else:
        return None
    if rec is None or not imms:
        return None
    # The record is at entry - rec. A C++ frame's handlers use ebp = record + 12.
    r = _cxx_frame(md, read, imms[-1], rec - 12)
    if r is not None:
        return r
    if len(imms) >= 2:          # SEH: ..., scope table, handler; ebp = record + 16
        # Every level the table holds: the prologue alone sets none
        # (`mov [ebp-4], N` comes later), so counting them there found
        # no __except block in Windows 2000's rpcrt4.
        out = {h for flt, h in scope_table(read, imms[-2], max(try_levels(insns), 64)) if flt}
        return (out, rec - 16) if out else None
    return None


def resume_points(md, read, insns):
    """frame()'s resume points alone, for drivers written before it."""
    f = frame(md, read, insns)
    return None if f is None else f[0]


def _selftest():
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    mem = {}

    def put(va, raw):
        mem.update({va + i: b for i, b in enumerate(raw)})

    def read(va, n):
        return bytes(mem.get(va + i, 0xCC) for i in range(n))
    # An MSVC6 guarded function at 0x1000: handler stub at 0x2000, FuncInfo at
    # 0x3000, one try block with one catch(...) whose funclet at 0x1100 resumes
    # at 0x1050.
    put(0x1000, bytes.fromhex('558bec6aff6800200000' '64a100000000' '50' '64892500000000'))
    put(0x2000, bytes.fromhex('b800300000' 'e900000000'))
    put(0x3000, struct.pack('<5I', 0x19930520, 1, 0x3100, 1, 0x3200))
    put(0x3200, struct.pack('<5I', 0, 0, 1, 1, 0x3300))
    put(0x3300, struct.pack('<4I', 0, 0, 0, 0x1100))
    put(0x1100, bytes.fromhex('b850100000' 'c3'))
    insns = list(md.disasm(read(0x1000, 24), 0x1000))
    assert resume_points(md, read, insns) == {0x1050}, resume_points(md, read, insns)
    # A plain function.
    assert resume_points(md, read, list(md.disasm(bytes.fromhex('558bec33c05dc3'), 0x4000))) is None
    # The same frame, frame-pointer omitted: the handlers' ebp is entry esp.
    put(0x1400, bytes.fromhex('6aff6800200000' '64a100000000' '50' '64892500000000'))
    fpo = list(md.disasm(read(0x1400, 24), 0x1400))
    assert frame(md, read, fpo) == ({0x1050}, 0), frame(md, read, fpo)
    assert frame(md, read, insns) == ({0x1050}, 4)
    # A __try with two levels: 0 an __except (filter 0x1700, block 0x1710),
    # 1 a __finally (no filter, so no resume point).
    put(0x1600, bytes.fromhex('558bec6aff6800400000' '6800500000' '64a100000000' '50' '64892500000000'
                              'c745fc00000000' 'c745fc01000000'))
    put(0x4000, struct.pack('<6I', 0xFFFFFFFF, 0x1700, 0x1710, 0, 0, 0x1720))
    put(0x5000, bytes.fromhex('558bec'))       # _except_handler3: not a FuncInfo stub
    seh = list(md.disasm(read(0x1600, 40), 0x1600))
    assert frame(md, read, seh) == ({0x1710}, 4), frame(md, read, seh)
    # The same table through XP's __SEH_prolog at 0x6000: push 0x20; push 0x4000; call 0x6000.
    put(0x6000, bytes.fromhex('6800500000') + SEH_PROLOG[5:])
    put(0x1800, bytes.fromhex('6a20' '6800400000' 'e8f4470000'))
    xp = list(md.disasm(read(0x1800, 12), 0x1800))
    assert frame(md, read, xp) == ({0x1710}, 4), frame(md, read, xp)
    # VC10 inline C++ frame: push ebp; mov ebp, esp; push -1; push handler;
    # mov eax, fs:[0]; push eax; push ecx; push esi; mov eax, cookie; xor eax, ebp;
    # push eax; lea eax, [ebp-0Ch]; mov fs:[0], eax
    put(0x7000, bytes.fromhex('558bec6aff6800200000' '64a100000000' '50' '51' '56' 'a160310000' '33c5' '50'
                              '8d45f4' '64a300000000'))
    vc10 = list(md.disasm(read(0x7000, 40), 0x7000))
    assert frame(md, read, vc10) == ({0x1050}, 4), frame(md, read, vc10)
    # VC10 /GS handler stub: mov edx,[esp+8]; lea eax,[edx+0Ch]; mov ecx,[edx-20h];
    # xor ecx,eax; call cookie; mov eax, FuncInfo; jmp __CxxFrameHandler3
    put(0x2100, bytes.fromhex('8b542408' '8d420c' '8b4ae0' '33c8' 'e800000000' 'b800300000' 'e900000000'))
    put(0x7100, bytes.fromhex('6aff6800210000' '64a100000000' '50' '83ec08' '8d442408' '64a300000000'))
    fpo10 = list(md.disasm(read(0x7100, 40), 0x7100))
    assert frame(md, read, fpo10) == ({0x1050}, 0), frame(md, read, fpo10)
    # __EH_prolog3 at 0x7800: push 0x14; mov eax, 0x2100; call 0x7800
    put(0x7800, EH_PROLOG3 + bytes.fromhex('53565789'))
    put(0x7200, bytes.fromhex('6a14' 'b800210000' 'e8f4050000'))
    p3 = list(md.disasm(read(0x7200, 12), 0x7200))
    assert frame(md, read, p3) == ({0x1050}, 4), frame(md, read, p3)
    # __SEH_prolog4 at 0x7900 with an EH4 table at 0x4100 (16-byte header,
    # top level -2): level 0 __except (filter 0x1700, block 0x1710).
    put(0x7900, bytes.fromhex('6800600000') + SEH_PROLOG4)
    put(0x4100, struct.pack('<4I', 0xFFFFFFFE, 0, 0xFFFFFFCC, 0) + struct.pack('<3I', 0xFFFFFFFE, 0x1700, 0x1710))
    put(0x7300, bytes.fromhex('6a10' '6800410000' 'e8f4050000'))
    s4 = list(md.disasm(read(0x7300, 12), 0x7300))
    assert frame(md, read, s4) == ({0x1710}, 4), frame(md, read, s4)
    # VC6 _EH_prolog: mov eax, 0x2000; call 0x8000 (a static _EH_prolog copy),
    # then the same through a jmp [iat] thunk at 0x8100 and a call [iat].
    put(0x8000, EH_PROLOG_VC6)
    put(0x8100, bytes.fromhex('ff2500900000'))
    put(0x7400, bytes.fromhex('b800200000' 'e8f60b0000' '83ec10'))
    put(0x7500, bytes.fromhex('b800200000' 'e8f60b0000' '83ec10'))
    put(0x7600, bytes.fromhex('b800200000' 'ff1500900000'))
    iat = {0x9000: ('MSVCRT.dll', '_EH_prolog')}
    v6 = list(md.disasm(read(0x7400, 13), 0x7400))
    assert frame(md, read, v6) == ({0x1050}, 4), frame(md, read, v6)
    th = list(md.disasm(read(0x7500, 13), 0x7500))
    assert frame(md, read, th) is None
    assert frame(md, read, th, iat_map=iat) == ({0x1050}, 4), frame(md, read, th, iat_map=iat)
    ci = list(md.disasm(read(0x7600, 11), 0x7600))
    assert frame(md, read, ci, iat_map=iat) == ({0x1050}, 4), frame(md, read, ci, iat_map=iat)
    assert frame(md, read, ci, iat_map={0x9000: ('MSVCRT.dll', 'free')}) is None
    assert eh_prolog_entries(read, 0x7400, 0x7700, iat) == [0x7400, 0x7500, 0x7600]
    put(0x8200, bytes.fromhex('ff2504900000'))
    put(0x7700, bytes.fromhex('50' 'e8fa0a0000' '83c404' 'ff1504900000' 'c3'))
    sj = list(md.disasm(read(0x7700, 16), 0x7700))
    assert setjmp_returns(read, sj, {0x9004: ('MSVCRT.dll', '_setjmp3')}) == {0x7706, 0x770F}
    print('eh32 selftest: ok')


if __name__ == '__main__':
    _selftest()
