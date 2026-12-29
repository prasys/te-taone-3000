#!/usr/bin/env python3
"""Apply the SC3K engine hooks (Big Cities, camera, sim QoL, GPU glyphs) to the lifted C shards.

    python3 tools/sc3k_hooks.py [--out work/lifted] [--verify] [--print-prelude]

Every hook names a dense-rebased VA from work/lifted/dense_layout.json (module base + RVA) and the exact
lifted C it expects at that instruction. A shard is rewritten only when every hook in the whole run
matched (fail-closed); a hook already applied is recognised by its `/* sc3k-hook:<id> */` marker and
left alone, so running twice changes nothing. --verify checks that every hook is applied and changes
nothing. run_lift.py calls apply_hooks(out) after each lift.
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TAG = re.compile(r'/\* 0x([0-9A-F]{8}): ')
LABEL = re.compile(r'^L_[0-9A-F]{8}:$')
PRELUDE_ID = 'prelude'

# Must match src/runtime/sc3k_mods.h (test_mods.sh compiles this prelude against it).
PRELUDE = '''/* sc3k-hook:prelude */
uint32_t sc3k_mod_dirt_depth(uint32_t cur_n);
uint32_t sc3k_mod_river_alloc_bytes(uint32_t cur_n);
uint32_t sc3k_mod_river_samples(uint32_t cur_n);
uint32_t sc3k_mod_river_shift(uint32_t cur_n);
uint32_t sc3k_mod_clamp_z(uint32_t n);
uint32_t sc3k_mod_largest_map_size(void);
uint32_t sc3k_mod_qfs24_decompress(uint32_t src_va, uint32_t dst_va, uint32_t orig_ret);
uint32_t sc3k_mod_qfs24_size(uint32_t src_va, uint32_t orig_ret);
int sc3k_mod_rci_traverse_next(uint32_t trav_va, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val);
void sc3k_mod_eco_cursor_build(uint32_t cur_va);
int sc3k_mod_eco_cursor_next(uint32_t cur_va, uint32_t out_x_va, uint32_t out_y_va, uint32_t *ret_val);
uint32_t sc3k_mod_power_cap(uint32_t layer_va);
uint32_t sc3k_mod_water_cap(uint32_t layer_va);
uint32_t sc3k_mod_reg_list_count(uint32_t list_va);
void sc3k_mod_reg_list_on_add(uint32_t list_va, uint32_t node_va);
uint32_t sc3k_mod_reg_list_find(uint32_t list_va, uint32_t val);
void sc3k_mod_reg_list_clear(uint32_t list_va);
uint32_t sc3k_mod_spr_journal_pack(uint32_t op, uint32_t x, uint32_t y, uint32_t zoom);
int sc3k_mod_spr_journal_apply(uint32_t iso_va);
int32_t sc3k_mod_cam_drag_divisor(void);
void sc3k_mod_cam_drag_keep_arrows(uint32_t view_outer_va);
int sc3k_mod_cam_translate_overscroll(uint32_t iso_va, float *dx, float *dy);
int sc3k_mod_sim_run_while_scrolling(void);
double sc3k_mod_sim_scroll_anim_rate(void);
uint32_t sc3k_mod_sim_clock_ms(void);
uint32_t sc3k_mod_siren_threshold(void);
uint32_t sc3k_mod_dstr256_clamp(uint32_t n);
uint32_t sc3k_mod_churn_value(uint32_t kind, uint32_t orig);
uint32_t sc3k_mod_abandon_roll(uint32_t site, uint32_t orig);
int sc3k_mod_abandon_post(uint32_t site);
int sc3k_mod_abandon_farm(uint32_t site);
void sc3k_mod_siren_position(uint32_t actor_va, uint32_t vehicle_va);
void sc3k_mod_siren_state(uint32_t actor_va, uint32_t vehicle_va, uint32_t state);
void sc3k_mod_siren_remove(uint32_t actor_va, uint32_t vehicle_va);
void sc3k_mod_siren_started(uint32_t actor_va);
uint32_t hle_vm_readable_bytes(uint32_t guest_va);
float sc3k_mod_spr_budget(void);
uint32_t sc3k_mod_spr_sleep_us(void);
float sc3k_mod_hwy_speed(float original);
int sc3k_mod_nopause_window(int opening);
int sc3k_mod_nopause_city_view(int holding);
void sc3k_mod_ticker_paint(uint32_t ticker_va);
uint32_t sc3k_mod_lv_avg_clamp(uint32_t sum, uint32_t count);
void sc3k_glyphs_record_draw(uint32_t font_va, uint32_t raster_va, int32_t x, int32_t y, uint32_t ch);
void sc3k_glyphs_capture_world_view(uint32_t iso_va);
void sc3k_mod_disaster_layer_init(uint32_t layer_va);
void sc3k_trains_begin(uint32_t producer_va);
void sc3k_trains_end(void);
uint32_t sc3k_trains_types_first(uint32_t orig);
uint32_t sc3k_trains_types_last(uint32_t orig);
uint32_t sc3k_trains_types_pick(uint32_t orig);
void sc3k_trains_vehicle_init(uint32_t vehicle_va, uint32_t desc_va);
void sc3k_trains_vehicle_shutdown(uint32_t vehicle_va);
uint32_t sc3k_trains_sound(uint32_t vehicle_va, uint32_t id);
void sc3k_rewards_fill(uint32_t adv_va, uint32_t catalog_va);
int sc3k_rewards_grey_rows(uint32_t mode);
int sc3k_rewards_select(uint32_t catalog_va, uint32_t list_va);
void sc3k_landmarks_feed(int site, uint32_t section_va, uint32_t callback_va, uint32_t context);
void sc3k_landmarks_retype(void);
int sc3k_landmarks_restamp(int site);
void sc3k_water_after_load(uint32_t holder_va, uint32_t id);
void sc3k_zoomkeep_after_zoom(uint32_t view_va);
int sc3k_forcebridge_begin(void);
void sc3k_forcebridge_enter(uint32_t manager_va, uint32_t frame_va);
void sc3k_forcebridge_end(void);
int sc3k_forcebridge_armed(void);
int sc3k_forcebridge_water(uint32_t cell_va);
int sc3k_forcebridge_deck(uint32_t x, uint32_t z, uint32_t out_va);
void sc3k_forcebridge_lowered(uint32_t x, uint32_t z, uint32_t out_va);
void sc3k_forcebridge_occupant(uint32_t cell_va, uint32_t obj_slot_va);
uint32_t sc3k_forcespan_body(uint32_t string_va);
int sc3k_forcetunnel_wants(void);
int sc3k_forcetunnel_armed(void);
int sc3k_forcetunnel_drag(uint32_t manager_va, uint32_t sp, uint32_t *ret);
int sc3k_forcetunnel_build(uint32_t manager_va, uint32_t frame_va, uint32_t sp);
static inline uint32_t sc3k_gridb_clamp(uint32_t v, uint32_t dim) {
    return (int32_t)v > (int32_t)dim - 1 ? dim - 1u : v;
}
/* sc3k-hook:prelude-end */
'''


class Hook:
    """kind: sub (replace text inside the instruction at va), before/after (insert lines around it),
    entry (after the function's first label), top (after its RECOMP_ENTER), every (sub in each of the `copies`
    lifted copies of an instruction that several functions share)."""

    def __init__(self, hid, mod, rva, kind, code=None, subs=None, expect=None, copies=1):
        self.copies = copies
        self.hid, self.mod, self.rva, self.kind, self.code, self.subs, self.expect = hid, mod, rva, kind, code, subs or [], expect

    def va(self, bases):
        return bases[self.mod] + self.rva


def sub(hid, mod, rva, *pairs):
    return Hook(hid, mod, rva, 'sub', subs=list(pairs))


def ins(kind, hid, mod, rva, code, expect=None):
    return Hook(hid, mod, rva, kind, code=code, expect=expect)


EARLY_RET = 'RECOMP_FLAGS_OUT(); esp += {n}; {{ RECOMP_REGS_OUT(); return; }}'


def early(n):
    return EARLY_RET.format(n=n)


def dirt_hooks():
    m = 'SIMDIRT.DLL'
    hs = [sub('dirt.size.%x' % r, m, r, ('PUSH32(esp, 0x00020402u);', 'PUSH32(esp, 0x00201002u);'))
          for r in (0x166E0, 0x132C3, 0x14159, 0x1469F)]
    hs += [sub('dirt.stride.%x' % r, m, r, ('(int64_t)(int32_t)(0x101u)', '(int64_t)(int32_t)(0x401u)'))
           for r in (0x12D0F, 0x12D2D, 0x12D4E, 0x12D6C, 0x130B0, 0x13FC0, 0x14512)]
    hs.append(sub('dirt.corner', m, 0x12D3E, ('ecx * 2 + 0x204)', 'ecx * 2 + 0x804)')))
    hs.append(sub('dirt.depth', m, 0x17F2F, ('PUSH32(esp, 8);', 'PUSH32(esp, sc3k_mod_dirt_depth(MEM32(eax)));')))
    hs.append(sub('dirt.river.alloc', m, 0x18831,
                  ('PUSH32(esp, 0x2000u);', 'PUSH32(esp, sc3k_mod_river_alloc_bytes(0u));')))
    hs.append(sub('dirt.river.count', m, 0x18A51, ('PUSH32(esp, 0x400u);', 'PUSH32(esp, sc3k_mod_river_samples(0u));')))
    hs.append(sub('dirt.river.loop', m, 0x18B37,
                  ('_flag_b = (uint32_t)(0x400u);', '_flag_b = (uint32_t)(sc3k_mod_river_samples(0u));')))
    hs.append(sub('dirt.river.shift', m, 0x18AAB,
                  ('(((ebx) >> 9) & 1u)', '(((ebx) >> (sc3k_mod_river_shift(0u) - 1u)) & 1u)'),
                  ('recomp_flags_pack((ebx >> 10u)', 'recomp_flags_pack((ebx >> sc3k_mod_river_shift(0u))'),
                  ('ebx = ebx >> 10u;', 'ebx = ebx >> sc3k_mod_river_shift(0u);')))
    return hs


def city_hooks():
    hs = [
        sub('init.clamp_z', 'SIMINIT.DLL', 0x0C0A3,
            ('MEM32(ecx + 0x40) = eax;', 'MEM32(ecx + 0x40) = sc3k_mod_clamp_z(eax);')),
        sub('ui.map_size', 'SIMUI.DLL', 0x5ECF8,
            ('MEM32(esi + 0x174) = 0x100u;', 'MEM32(esi + 0x174) = sc3k_mod_largest_map_size();')),
        sub('rz.qfs24.dec', 'GZResourceD.dll', 0x15B80,
            ('RECOMP_CALL(sub_00655CB1);',
             '{ const uint32_t _q_src = MEM32(esp), _q_dst = MEM32(esp + 8u); RECOMP_CALL(sub_00655CB1); '
             'eax = sc3k_mod_qfs24_decompress(_q_src, _q_dst, eax); }')),
        sub('rz.qfs24.size', 'GZResourceD.dll', 0x15BEB,
            ('RECOMP_CALL(sub_00655C5F);',
             '{ const uint32_t _q_src = MEM32(esp); RECOMP_CALL(sub_00655C5F); eax = sc3k_mod_qfs24_size(_q_src, eax); }')),
        ins('entry', 'rci.traverse', 'SIMRCI.DLL', 0x31A78,
            '{ uint32_t _rv = 0; if (sc3k_mod_rci_traverse_next(ecx, MEM32(esp + 4u), MEM32(esp + 8u), &_rv)) '
            '{ eax = _rv; %s } }' % early(12)),
        sub('rci.lvwrap', 'SIMRCI.DLL', 0x1D650,
            ('MEM8(esi + 0xC0) = (uint8_t)(LO8(eax));',
             'eax = sc3k_mod_lv_avg_clamp(MEM32(esi + 0xC8), ecx); MEM8(esi + 0xC0) = (uint8_t)(LO8(eax));')),
        ins('top', 'eco.build.this', 'SIMECO.DLL', 0xA3EB, 'const uint32_t _sc3k_eco_cur = ecx;'),
        ins('before', 'eco.build.exit', 'SIMECO.DLL', 0xA578, 'sc3k_mod_eco_cursor_build(_sc3k_eco_cur);'),
        ins('entry', 'eco.next', 'SIMECO.DLL', 0xA5A7,
            '{ uint32_t _rv = 0; if (sc3k_mod_eco_cursor_next(ecx, MEM32(esp + 4u), MEM32(esp + 8u), &_rv)) '
            '{ eax = _rv; %s } }' % early(12)),
        sub('util.power_cap', 'SIMUTIL.DLL', 0x04E85, ('PUSH32(esp, 0x258u);', 'PUSH32(esp, sc3k_mod_power_cap(esi));')),
        sub('util.water_cap', 'SIMUTIL.DLL', 0x0EAB9, ('PUSH32(esp, 0x1F4u);', 'PUSH32(esp, sc3k_mod_water_cap(ebx));')),
        ins('entry', 'city.reglist.count', 'SIMCITY.DLL', 0x1DB0, 'eax = sc3k_mod_reg_list_count(ecx); ' + early(4)),
        sub('city.reglist.add', 'SIMCITY.DLL', 0x1C15,
            ('RECOMP_CALL(sub_007D1DC0);',
             '{ const uint32_t _rl = ecx; RECOMP_CALL(sub_007D1DC0); '
             'sc3k_mod_reg_list_on_add(_rl, MEM32(MEM32(_rl) + 4u)); }')),
        ins('before', 'city.reglist.find', 'SIMCITY.DLL', 0x1C80,
            '{ const uint32_t _rn = sc3k_mod_reg_list_find(ecx, MEM32(ebp + 0x8)); edi = MEM32(ebp + 0x8); '
            'edx = MEM32(ecx); if (_rn) { eax = _rn; goto L_007D1CA7; } goto L_007D1C96; }'),
        ins('entry', 'city.reglist.clear', 'SIMCITY.DLL', 0x2120, 'sc3k_mod_reg_list_clear(ecx);'),
        sub('city.clock_ms', 'SIMCITY.DLL', 0x9D98, ('PUSH32(esp, 0x3E8u);', 'PUSH32(esp, sc3k_mod_sim_clock_ms());')),
    ]
    return hs


def simrun_hooks():
    hs = [sub('dstr256.%x' % r, 'SIMDSTR.DLL', r,
              ('RECOMP_ICALL(MEM32(eax + 0x%X));' % off,
               'RECOMP_ICALL(MEM32(eax + 0x%X)); eax = sc3k_mod_dstr256_clamp(eax);' % off))
          for r, off in ((0x1E2E5, 0xA8), (0x1E2F4, 0xAC))]
    globals_by_site = ((0x29503, 0x1005802C, 0), (0x1033B, 0x10057554, 0), (0x187CB, 0x100576E4, 0),
                       (0x2946E, 0x10058020, 1), (0x102A6, 0x10057548, 1), (0x18749, 0x100576D8, 1),
                       (0x294CF, 0x10058028, 2), (0x10307, 0x10057550, 2), (0x187A2, 0x100576E0, 2))
    for r, guest_global, kind in globals_by_site:
        dense_global = 0x00B00000 + guest_global - 0x10000000
        hs.append(sub('rci.churn.%x' % r, 'SIMRCI.DLL', r,
                      ('_flag_b = (uint32_t)(MEM32(0x%X));' % dense_global,
                       '_flag_b = (uint32_t)(sc3k_mod_churn_value(%du, MEM32(0x%X)));' % (kind, dense_global))))
    roll_sites = (0x2951B, 0x10353, 0x18557, 0x2939D, 0x101D5, 0x18630)
    for i, r in enumerate(roll_sites):
        hs.append(sub('rci.abandon.roll.%x' % r, 'SIMRCI.DLL', r,
                      ('RECOMP_CALL(sub_00B39A9A);',
                       'RECOMP_CALL(sub_00B39A9A); eax = sc3k_mod_abandon_roll(%du, eax);' % i)))
        hs[-1].expect = 'call 0xb39a9a'
    post_sites = (0x2934F, 0x2942A, 0x10187, 0x10262, 0x18523, 0x18616, 0x18705)
    for i, r in enumerate(post_sites):
        target = 'sub_00B29A38' if i < 4 else 'sub_00B191FE'
        hs.append(sub('rci.abandon.post.%x' % r, 'SIMRCI.DLL', r,
                      ('RECOMP_CALL(%s);' % target,
                       'RECOMP_FLAGS_OUT(); if (!sc3k_mod_abandon_post(%du)) RECOMP_CALL(%s);' % (i, target))))
    farm_sites = ((0x18508, 0x1850B), (0x185FB, 0x185FE), (0x186E7, 0x186EA))
    for i, (r, _) in enumerate(farm_sites):
        hs.append(sub('rci.abandon.farm.%x' % r, 'SIMRCI.DLL', r,
                      ('RECOMP_ICALL(MEM32(eax + 0x5C));',
                       'RECOMP_FLAGS_OUT(); if (sc3k_mod_abandon_farm(%du)) esp += 4u; '
                       'else RECOMP_ICALL(MEM32(eax + 0x5C));' % i)))
        hs[-1].expect = 'call dword ptr [eax + 0x5c]'
    hs += [ins('entry', 'audio.siren.position', 'AUDIO.DLL', 0x134FB,
               'sc3k_mod_siren_position(ecx, MEM32(esp + 4u));', 'push ebp'),
           ins('entry', 'audio.siren.remove13', 'AUDIO.DLL', 0x13873,
               'sc3k_mod_siren_remove(ecx, MEM32(esp + 4u));', 'mov eax, dword ptr [esp + 4]'),
           ins('entry', 'audio.siren.state', 'AUDIO.DLL', 0x138A8,
               'sc3k_mod_siren_state(ecx, MEM32(esp + 4u), MEM32(esp + 8u));', 'mov edx, dword ptr [ecx + 0x88]'),
           ins('entry', 'audio.siren.remove21', 'AUDIO.DLL', 0x13B5A,
               'sc3k_mod_siren_remove(ecx, MEM32(esp + 4u));', 'mov eax, dword ptr [esp + 4]'),
           sub('audio.siren.started', 'AUDIO.DLL', 0x1380A,
               ('RECOMP_ICALL(MEM32(edx + 0x1C));',
                'sc3k_mod_siren_started(esi); RECOMP_ICALL(MEM32(edx + 0x1C));'))]
    return hs


# SIMSPR cell records keep x/y as bytes at +8/+9; the high bytes live in the free +0x12/+0x13 (+10 from each).
ANCHOR_WRITES = [
    ('before', 0x05EC7, 'MEM16(eax + edx + 0x12) = 0;'),
    ('after', 0x07BEB, 'MEM8(eax + 0x12) = (uint8_t)(MEM32(ebp + (-0x8)) >> 8); MEM8(eax + 0x13) = (uint8_t)(ebx >> 8);'),
    ('after', 0x07CA4, 'MEM8(eax + 0x12) = (uint8_t)(MEM32(ebp + (-0x8)) >> 8); MEM8(eax + 0x13) = (uint8_t)(ebx >> 8);'),
    ('before', 0x07FDF, 'MEM8(edi + 0x12) = (uint8_t)(MEM8(edi + 0x12) & LO8(eax)); '
                        'MEM8(edi + 0x13) = (uint8_t)(MEM8(edi + 0x13) & LO8(eax));'),
]
ANCHOR_READS = [
    (0x0805E, 6), (0x08068, 6), (0x08083, 5), (0x08095, 5), (0x08B4A, 6), (0x08B52, 6), (0x08C0C, 6), (0x08C14, 6),
    (0x0928C, 5), (0x09297, 7), (0x0993F, 8), (0x09AC3, 8), (0x09AD3, 7), (0x0A4DA, 5), (0x0A4EC, 5), (0x0AEC2, 8),
    (0x0B124, 8), (0x0B161, 8), (0x0B229, 8), (0x0B232, 5), (0x0B3B1, 8), (0x0C155, 8), (0x0C686, 8), (0x0C6A5, 5),
    (0x0C6AA, 5), (0x0D06C, 5), (0x0D071, 5), (0x0D4B8, 7), (0x0D4BF, 7), (0x0D4D2, 5), (0x0D4D7, 5), (0x0D646, 6),
    (0x0D652, 7), (0x0F2ED, 8), (0x0F511, 7), (0x0F518, 6), (0x0F55A, 8), (0x0F708, 5), (0x0F71A, 6),
]
ANCHOR_READ_COUNT = 48
READ_RX = re.compile(r'^(?P<ind>\s*)(?P<dst>e[a-ds][xpi]) = \(uint32_t\)MEM8\((?P<base>.+) \+ 0x(?P<off>[89])\); '
                     r'(?P<tail>/\* 0x[0-9A-F]{8}: movzx .*\*/)$')


def spr_hooks():
    m = 'SIMSPR.DLL'
    hs = [ins(k, 'spr.anchor.w.%x' % r, m, r, code) for k, r, code in ANCHOR_WRITES]
    hs += [Hook('spr.anchor.r.%x' % r, m, r, 'anchor_read', subs=[n]) for r, n in ANCHOR_READS]
    pack = ('MEM32(ebp + (-0x4)) = sc3k_mod_spr_journal_pack(%du, MEM32(esi + 0x3D8), MEM32(esi + 0x3DC), '
            '(uint32_t)(int32_t)(int8_t)MEM8(esi + 0x428));')
    hs += [
        ins('after', 'spr.journal.release', m, 0x08BB0, pack % 0),
        ins('after', 'spr.journal.realize', m, 0x08C6B, pack % 2),
        ins('entry', 'spr.journal.apply', m, 0x08DD4,
            '{ RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); const int _sj = sc3k_mod_spr_journal_apply(ecx); '
            'RECOMP_REGS_IN(); if (_sj) { esp += 4; RECOMP_REGS_OUT(); return; } }'),
        ins('after', 'spr.gridb.cedb.row', m, 0x0CFAB, 'eax = sc3k_gridb_clamp(eax, MEM32(esi + 0x388));'),
        sub('spr.gridb.cedb.col', m, 0x0CFBC,
            ('eax = eax + MEM32(ebp + 0xC);', 'eax = eax + sc3k_gridb_clamp(MEM32(ebp + 0xC), MEM32(esi + 0x384));')),
        ins('before', 'spr.gridb.d0f5.row', m, 0x0D281, 'eax = sc3k_gridb_clamp(eax, MEM32(esi + 0x388));'),
        sub('spr.gridb.d0f5.col', m, 0x0D28F,
            ('eax = eax + MEM32(ebp + (-0x1C));',
             'eax = eax + sc3k_gridb_clamp(MEM32(ebp + (-0x1C)), MEM32(esi + 0x384));')),
        ins('after', 'spr.gridb.be25.row', m, 0x0C412, 'eax = sc3k_gridb_clamp(eax, MEM32(esi + 0x388));'),
        sub('spr.gridb.be25.col', m, 0x0C423,
            ('eax = eax + MEM32(ebp + (-0x18));',
             'eax = eax + sc3k_gridb_clamp(MEM32(ebp + (-0x18)), MEM32(esi + 0x384));')),
        ins('before', 'spr.gridb.ef50', m, 0x0EF50,
            'MEM32(esp + 0x8) = sc3k_gridb_clamp(MEM32(esp + 0x8), MEM32(ecx + 0x388)); '
            'MEM32(esp + 0x4) = sc3k_gridb_clamp(MEM32(esp + 0x4), MEM32(ecx + 0x384));'),
        sub('spr.cam.overscroll', m, 0x1D594,
            ('if (TEST_Z(_flag_a, _flag_b)) goto L_00BAD5BC;',
             'if (TEST_Z(_flag_a, _flag_b)) { float _odx = (float)(int32_t)MEM32(ebp + (-0xC)), '
             '_ody = (float)(int32_t)MEM32(ebp + (-0x4)); int _oko; RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); '
             '_oko = sc3k_mod_cam_translate_overscroll(esi, &_odx, &_ody); RECOMP_REGS_IN(); '
             'if (!_oko) goto L_00BAD5BC; MEM32(ebp + (-0xC)) = (uint32_t)(int32_t)lrintf(_odx); '
             'MEM32(ebp + (-0x4)) = (uint32_t)(int32_t)lrintf(_ody); }')),
        sub('spr.cam.drag_div.x', m, 0x43A5D,
            ('PUSH32(esp, 0xFFFFFFFEu);', 'PUSH32(esp, (uint32_t)sc3k_mod_cam_drag_divisor());')),
        sub('spr.cam.drag_div.y', m, 0x43A67,
            ('PUSH32(esp, 0xFFFFFFFEu);', 'PUSH32(esp, (uint32_t)sc3k_mod_cam_drag_divisor());')),
        ins('top', 'spr.cam.edge.this', m, 0x43A38,
            'const uint32_t _sc3k_view = ecx; const int _sc3k_main = !g_alias_entry;'),
        ins('before', 'spr.cam.edge.exit', m, 0x43DAC, 'if (_sc3k_main) sc3k_mod_cam_drag_keep_arrows(_sc3k_view);'),
        sub('spr.sim.run_scrolling', m, 0x4401A,
            ('if (CMP_NE(_flag_a, _flag_b)) goto L_00BD402E;',
             'if (sc3k_mod_sim_run_while_scrolling() || CMP_NE(_flag_a, _flag_b)) goto L_00BD402E;')),
    ]
    hs += [sub('spr.sim.anim_rate.%x' % r, m, r, ('fp_push(0.0);', 'fp_push(sc3k_mod_sim_scroll_anim_rate());'))
           for r in (0x43DE7, 0x43F60, 0x44003)]
    hs.append(ins('entry', 'spr.view.world_rect', m, 0x0DB86, 'sc3k_glyphs_capture_world_view(ecx);'))
    hs += [
        sub('spr.loader.budget', m, 0x08AAF,
            ('(double)*(float*)ADDR(esi + 0x3D4)', '(double)sc3k_mod_spr_budget()')),
        sub('spr.loader.sleep', m, 0x08CD5,
            ('PUSH32(esp, 0x4E20u);', 'PUSH32(esp, sc3k_mod_spr_sleep_us());')),
        sub('spr.imgref.first', m, 0x12BF4, ('RECOMP_ICALL(MEM32(edx + 0x4));', '{ }')),
        sub('spr.imgref.second', m, 0x12C62, ('RECOMP_ICALL(MEM32(edx + 0x4));', '{ }')),
    ]
    hs += [sub('spr.nullimg.%s' % tag, m, call_rva,
               ('RECOMP_CALL(sub_%08X);' % target,
                '{ if (!ecx || hle_vm_readable_bytes(ecx) < 12u || !MEM32(ecx + 8u)) eax = 0; '
                'else RECOMP_CALL(sub_%08X); }' % target))
           for tag, call_rva, target in (('prepare', 0x15A0, 0x00B915A8),
                                         ('unprepare', 0x15D2, 0x00B915DA))]
    hs.append(sub('strtsim.hwy_speed', 'STRTSIM.DLL', 0x1DDC8,
                  ('fp_push(*(float*)&MEM32(ecx + 0x24));',
                   'fp_push(sc3k_mod_hwy_speed(*(float*)&MEM32(ecx + 0x24)));')))
    return hs


def misc_hooks():
    return [
        sub('strt.siren.%x' % r, 'STRTSIM.DLL', r,
            ('_flag_b = (uint32_t)(0x50u);', '_flag_b = (uint32_t)(sc3k_mod_siren_threshold());'))
        for r in (0x198CC, 0x1B44C)
    ] + [
        ins('entry', 'svc.draw_glyph', 'GZServiceD.dll', 0x06E54,
            'sc3k_glyphs_record_draw(ecx, MEM32(esp + 4u), (int32_t)MEM32(esp + 8u), (int32_t)MEM32(esp + 12u), '
            'MEM32(esp + 16u));'),
    ] + [
        ins('entry', 'ticker.paint.%s' % m.split('.')[0].lower(), m, r, 'sc3k_mod_ticker_paint(ecx);')
        for m, r in (('SC3U.exe', 0x446B2), ('GZWIND.DLL', 0x1D72B))
    ] + [
        sub('nopause.window.%s' % hid, mod, r,
            (call, '{ if (!sc3k_mod_nopause_window(%d)) %s }' % (opening, call)))
        for hid, mod, r, opening, call in (
            ('budget.open', 'SIMMISC.DLL', 0x0C28E, 1, 'RECOMP_ICALL(MEM32(eax + 0x21C));'),
            ('budget.close', 'SIMMISC.DLL', 0x0C2FB, 0, 'RECOMP_ICALL(MEM32(eax + 0x220));'),
            ('prefs.open', 'SIMUI.DLL', 0x10A7E, 1, 'RECOMP_ICALL(MEM32(edx + 0x21C));'),
            ('prefs.close', 'SIMUI.DLL', 0x10B7F, 0, 'RECOMP_ICALL(MEM32(eax + 0x220));'),
            ('lists.open', 'SIMUI.DLL', 0x119BC, 1, 'RECOMP_ICALL(MEM32(eax + 0x21C));'),
            ('lists.close', 'SIMUI.DLL', 0x11AC3, 0, 'RECOMP_ICALL(MEM32(eax + 0x220));'),
        )
    ] + [
        sub('nopause.city_view.%s' % action, 'SIMSPR.DLL', r,
            (call, '{ if (!sc3k_mod_nopause_city_view(%d)) %s }' % (holding, call)))
        for action, r, holding, call in (
            ('hold', 0x490A6, 1, 'RECOMP_ICALL(MEM32(edx + 0x21C));'),
            ('release', 0x4906E, 0, 'RECOMP_ICALL(MEM32(edx + 0x220));'),
        )
    ]


def trains_hooks():
    """Modern trains (sc3k_trains.c) and the disaster layer's uninitialised field."""
    m = 'STRTSIM.DLL'
    hs = [
        sub('trains.create', m, 0x17A4C,
            ('RECOMP_CALL(sub_00D275C9);',
             '{ RECOMP_REGS_OUT(); sc3k_trains_begin(esi); RECOMP_REGS_IN(); RECOMP_CALL(sub_00D275C9); '
             'sc3k_trains_end(); }')),
        sub('trains.types.last', m, 0x17745,
            ('eax = MEM32(ecx + 0x4);', 'eax = sc3k_trains_types_last(MEM32(ecx + 0x4));')),
        sub('trains.types.first', m, 0x17748, ('ecx = MEM32(ecx);', 'ecx = sc3k_trains_types_first(MEM32(ecx));')),
        sub('trains.types.pick', m, 0x1775E,
            ('eax = eax + MEM32(ecx + 0x20);', 'eax = eax + sc3k_trains_types_pick(MEM32(ecx + 0x20));')),
        ins('after', 'trains.vehicle.init', m, 0x1AD0E, 'sc3k_trains_vehicle_init(esi, eax);',
            'mov dword ptr [esi + 0xf8], eax'),
        ins('before', 'trains.vehicle.shutdown', m, 0x1CB28, 'sc3k_trains_vehicle_shutdown(esi);',
            'mov ecx, dword ptr [esi + 0xf8]'),
        sub('trains.sound.push', m, 0x1742D,
            ('PUSH32(esp, MEM32(eax + 0x30));', 'PUSH32(esp, sc3k_trains_sound(edi, MEM32(eax + 0x30)));')),
    ]
    # Every other read of the descriptor's sound id: add, move and remove must name the same id.
    for r, dst, base, vehicle in ((0x1AD3F, 'eax', 'edx', 'esi'), (0x173F3, 'eax', 'eax', 'edi'),
                                  (0x18797, 'ecx', 'eax', 'edi'), (0x187BE, 'edx', 'edx', 'edi'),
                                  (0x187DE, 'edx', 'edx', 'edi'), (0x1CA4E, 'eax', 'eax', 'esi')):
        hs.append(sub('trains.sound.%x' % r, m, r,
                      ('%s = MEM32(%s + 0x30);' % (dst, base),
                       '%s = sc3k_trains_sound(%s, MEM32(%s + 0x30));' % (dst, vehicle, base))))
    hs.append(sub('dstr.layer_init', 'SIMDSTR.DLL', 0x227D9,
                  ('RECOMP_CALL(sub_00967978);',
                   'RECOMP_CALL(sub_00967978); sc3k_mod_disaster_layer_init(eax);')))
    return hs


def rewards_hooks():
    """Locked rewards in the Rewards window: add the rows after the stock fill, grey them, gate their selection."""
    return [
        sub('rewards.fill', 'SIMADV.DLL', 0x0B0A8,
            ('RECOMP_CALL(sub_0082B1DD);',
             '{ const uint32_t _rwa = ecx, _rwc = MEM32(esp); RECOMP_CALL(sub_0082B1DD); RECOMP_REGS_OUT(); '
             'sc3k_rewards_fill(_rwa, _rwc); RECOMP_REGS_IN(); }')),
        Hook('rewards.row', 'SIMUI.DLL', 0x68AC4, 'every', copies=2,
             subs=[('if (CMP_NE(_flag_a, _flag_b)) goto L_00C78B24;',
                    'if (CMP_NE(_flag_a, _flag_b) && !sc3k_rewards_grey_rows(MEM32(edi + 0x24))) goto L_00C78B24;')]),
        ins('before', 'rewards.select', 'SIMUI.DLL', 0x69281,
            'if (MEM32(esi + 0x24) == 0x62E92553u) { int _rwh; RECOMP_REGS_OUT(); '
            '_rwh = sc3k_rewards_select(esi, MEM32(ebp + (-0x10))); RECOMP_REGS_IN(); if (_rwh) goto L_00C794D3; }',
            'cmp dword ptr [esi + 0x24], 0x22e92581'),
    ]


def landmark_hooks():
    # Site numbers are the SC3K_LM_* enum in sc3k_mods.h. The rows follow each stock EnumEntries call, with its
    # section string, callback and context read off the stack before the callee pops them.
    hs = []
    for hid, mod, r, site, target in (
            ('types', 'SC3U.exe', 0x0BC80, 0, 'sub_00486F55'),
            ('hierarchy', 'SC3U.exe', 0x0BCCB, 1, 'sub_00486F55'),
            ('landvalue', 'SIMRCI.DLL', 0x1B663, 2, 'sub_00B3C877'),
            ('aura', 'SIMMISC.DLL', 0x01450, 3, 'sub_00A91A5B'),
            ('crime', 'SIMSERV.DLL', 0x063C5, 4, 'sub_00B76F08'),
            ('pollution', 'SIMECO.DLL', 0x047D1, 5, 'sub_009C5C93'),
            ('valve', 'SIMRCI.DLL', 0x2E12D, 6, 'sub_00B3C877')):
        hs.append(sub('landmarks.%s' % hid, mod, r,
                      ('RECOMP_CALL(%s);' % target,
                       '{ const uint32_t _lm_sec = MEM32(esp), _lm_cb = MEM32(esp + 4u), _lm_ctx = MEM32(esp + 8u); '
                       'RECOMP_CALL(%s); RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); '
                       'sc3k_landmarks_feed(%d, _lm_sec, _lm_cb, _lm_ctx); RECOMP_REGS_IN(); }' % (target, site))))
    for hid, r, first in (('load', 0x02CC2, 'mov eax, 0xa06831'), ('new', 0x023E8, 'push ebp')):
        hs.append(ins('entry', 'landmarks.retype.%s' % hid, 'SIMGEOM.DLL', r,
                      '{ RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); sc3k_landmarks_retype(); RECOMP_REGS_IN(); }', first))
    for hid, mod, r, site, slot in (('crime', 'SIMSERV.DLL', 0x0776E, 4, '(-0x10)'),
                                    ('pollution', 'SIMECO.DLL', 0x077D7, 5, '(-0x18)')):
        store = 'MEM8(ebp + %s) = (uint8_t)(MEM8(ebp + %s) & 0);' % (slot, slot)
        hs.append(sub('landmarks.restamp.%s' % hid, mod, r,
                      (store, 'if (!sc3k_landmarks_restamp(%d)) %s' % (site, store))))
    return hs


def water_hooks():
    """Water colours (sc3k_water.c): overwrite palettes 6..8 after SIMDIRT's stock load returns."""
    m = 'SIMDIRT.DLL'
    return [
        ins('top', 'water.load.args', m, 0x16CCE,
            'const uint32_t _sc3k_pal = ecx, _sc3k_pal_id = MEM32(esp + 4u);'),
        ins('before', 'water.load.done', m, 0x1705A, 'sc3k_water_after_load(_sc3k_pal, _sc3k_pal_id);', 'ret 4'),
    ]


def zoomkeep_hooks():
    """Zoom keep (sc3k_zoomkeep.c): the end of the city view's ZoomIn and ZoomOut, where esi is still the view."""
    return [ins('before', 'zoomkeep.%x' % r, 'SIMSPR.DLL', r, 'sc3k_zoomkeep_after_zoom(esi);',
                'mov ecx, dword ptr [ebp - 0xc]')
            for r in (0x42F17, 0x430B4)]


def bridge_hooks():
    """Forced bridges over land (sc3k_forcebridge.c): wrap the one bridge-builder call and, inside the builder, answer
    its water, occupant and deck-height reads for the span."""
    m = 'SIMNTWRK.DLL'
    hs = [
        sub('forcebridge.call', m, 0x14D9E,
            ('RECOMP_ICALL(MEM32(edx + 0x144));',
             '{ int _fb; RECOMP_REGS_OUT(); _fb = sc3k_forcebridge_begin(); RECOMP_REGS_IN(); '
             'if (_fb == 2) { eax = 1u; esp += 24u; } else { RECOMP_ICALL(MEM32(edx + 0x144)); '
             'if (_fb) { RECOMP_REGS_OUT(); sc3k_forcebridge_end(); RECOMP_REGS_IN(); } } }')),
        ins('before', 'forcebridge.enter', m, 0x1241, 'sc3k_forcebridge_enter(ecx, ebp);', 'mov ebx, ecx'),
        sub('forcebridge.water', m, 0x12EB,
            ('RECOMP_CALL(sub_00AD6D69);',
             '{ const int _fbw = sc3k_forcebridge_water(edi); if (_fbw >= 0) { SET_LO8(eax, _fbw); esp += 4u; } '
             'else RECOMP_CALL(sub_00AD6D69); }')),
        sub('forcebridge.occupant', m, 0x1304,
            ('RECOMP_ICALL(MEM32(eax + 0x78));',
             'RECOMP_ICALL(MEM32(eax + 0x78)); if (sc3k_forcebridge_armed()) { RECOMP_REGS_OUT(); '
             'sc3k_forcebridge_occupant(edi, ebp - 0x98u); RECOMP_REGS_IN(); }')),
    ]
    for r in (0x1368, 0x13B9):
        hs.append(sub('forcebridge.deck.%x' % r, m, r,
                      ('RECOMP_CALL(sub_00ADA5B5);',
                       'if (sc3k_forcebridge_deck(MEM32(esp), MEM32(esp + 4u), MEM32(esp + 8u))) '
                       '{ SET_LO8(eax, 1); esp += 12u; } else RECOMP_CALL(sub_00ADA5B5);')))
    for r in (0x1DBB, 0x1DF4):
        hs.append(sub('forcebridge.lower.%x' % r, m, r,
                      ('RECOMP_CALL(sub_00ADA5B5);',
                       '{ const uint32_t _fbx = MEM32(esp), _fbz = MEM32(esp + 4u), _fbo = MEM32(esp + 8u); '
                       'RECOMP_CALL(sub_00ADA5B5); sc3k_forcebridge_lowered(_fbx, _fbz, _fbo); }')))
    return hs


def tunnel_hooks():
    """Force tunnel (sc3k_forcetunnel.c) and the forced spans' dialog text (sc3k_forcespan.c)."""
    m = 'SIMNTWRK.DLL'
    return [
        ins('entry', 'tunnel.drag', m, 0x14A23,
            'if (sc3k_forcetunnel_wants()) { uint32_t _ftr = 0; int _fth; RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); '
            '_fth = sc3k_forcetunnel_drag(ecx, esp, &_ftr); RECOMP_REGS_IN(); '
            'if (_fth) { eax = _ftr; esp += 36; { RECOMP_REGS_OUT(); return; } } }',
            'mov eax, 0xae79dc'),
        sub('tunnel.build', m, 0x14FA3,
            ('RECOMP_ICALL(MEM32(edi + 0x13C));',
             '{ int _ft = -1; if (sc3k_forcetunnel_armed()) { RECOMP_REGS_OUT(); '
             '_ft = sc3k_forcetunnel_build(ecx, ebp, esp); RECOMP_REGS_IN(); } '
             'if (_ft < 0) RECOMP_ICALL(MEM32(edi + 0x13C)); else { esp += 0x3Cu; SET_LO8(eax, _ft); } }')),
        ins('before', 'forcespan.body', m, 0x060DC, 'MEM32(esp) = sc3k_forcespan_body(MEM32(esp));',
            'call 0xac7071'),
    ]


def all_hooks():
    return dirt_hooks() + city_hooks() + simrun_hooks() + spr_hooks() + misc_hooks() + trains_hooks() + rewards_hooks() \
        + landmark_hooks() + water_hooks() + zoomkeep_hooks() + bridge_hooks() + tunnel_hooks()


class HookError(Exception):
    pass


def marker(hid):
    return '/* sc3k-hook:%s */' % hid


def block_of(lines, va):
    """Indices of the lines tagged with va, plus the untagged lines that continue the last of them."""
    tag = '/* 0x%08X: ' % va
    idx = [i for i, l in enumerate(lines) if tag in l]
    if not idx:
        return []
    if idx[-1] - idx[0] > 8:
        raise HookError('instruction 0x%08X is split across the shard' % va)
    out = list(range(idx[0], idx[-1] + 1))
    j = idx[-1] + 1
    while j < len(lines) and lines[j].startswith('    ') and not TAG.search(lines[j]) \
            and not LABEL.match(lines[j].strip()):
        out.append(j)
        j += 1
    return out


def func_start(lines, va):
    head = 'void sub_%08X(void) {' % va
    for i, l in enumerate(lines):
        if l.startswith(head):
            return i
    return -1


def apply_one(lines, h, va):
    """Returns 1 if applied now, 0 if already applied; raises HookError on any mismatch."""
    mk = marker(h.hid)
    if h.kind == 'every':
        return apply_every(lines, h, va, mk)
    if any(mk in l for l in lines):
        return 0
    if h.kind in ('entry', 'top'):
        s = func_start(lines, va)
        if s < 0:
            raise HookError('%s: no function sub_%08X' % (h.hid, va))
        want = 'L_%08X:' % va if h.kind == 'entry' else 'RECOMP_ENTER(0x%08Xu);' % va
        if h.expect and not any(('/* 0x%08X: %s */' % (va, h.expect)) in line for line in lines[s + 1:s + 20]):
            raise HookError('%s: expected lifted instruction `%s` at 0x%08X' % (h.hid, h.expect, va))
        for i in range(s + 1, min(s + 16, len(lines))):
            if lines[i].strip() == want:
                lines.insert(i + 1, '    %s %s' % (h.code, mk))
                return 1
        raise HookError('%s: %s not found in sub_%08X' % (h.hid, want, va))
    blk = block_of(lines, va)
    if not blk:
        raise HookError('%s: no lifted instruction at 0x%08X' % (h.hid, va))
    if h.expect and not any(('/* 0x%08X: %s */' % (va, h.expect)) in lines[i] for i in blk):
        raise HookError('%s: expected lifted instruction `%s` at 0x%08X' % (h.hid, h.expect, va))
    if h.kind == 'before':
        lines.insert(blk[0], '    %s %s' % (h.code, mk))
        return 1
    if h.kind == 'after':
        tag = '/* 0x%08X: ' % va
        last = max(i for i in blk if tag in lines[i])
        lines.insert(last + 1, '    %s %s' % (h.code, mk))
        return 1
    if h.kind == 'anchor_read':
        return anchor_read(lines, h, va, mk)
    for old, new in h.subs:
        hits = [i for i in blk if old in lines[i]]
        if len(hits) != 1 or lines[hits[0]].count(old) != 1:
            raise HookError('%s: expected one `%s` at 0x%08X, found %d' % (h.hid, old, va, len(hits)))
        lines[hits[0]] = lines[hits[0]].replace(old, new)
    for i in sorted({i for i in blk for old, new in h.subs if new in lines[i]}):
        lines[i] += ' ' + mk
    return 1


def apply_every(lines, h, va, mk):
    old, new = h.subs[0]
    hits = [i for i, l in enumerate(lines) if '/* 0x%08X: ' % va in l]
    done = sum(mk in lines[i] for i in hits)
    if len(hits) != h.copies or done not in (0, h.copies):
        raise HookError('%s: %d copies of 0x%08X (%d hooked), expected %d' % (h.hid, len(hits), va, done, h.copies))
    if done:
        return 0
    if any(lines[i].count(old) != 1 for i in hits):
        raise HookError('%s: expected `%s` in every copy of 0x%08X' % (h.hid, old, va))
    for i in hits:
        lines[i] = lines[i].replace(old, new) + ' ' + mk
    return 1


def anchor_read(lines, h, va, mk):
    n = h.subs[0]
    hit = 0
    for i, l in enumerate(lines):
        m = TAG.search(l)
        if not m or not va <= int(m.group(1), 16) < va + n:
            continue
        r = READ_RX.match(l)
        if not r:
            continue
        lines[i] = '%s{ const uint32_t _a16 = %s + 0x%s; %s = (uint32_t)MEM8(_a16) | ((uint32_t)MEM8(_a16 + 10u) << 8); } %s %s' % (
            r.group('ind'), r.group('base'), r.group('off'), r.group('dst'), r.group('tail'), mk)
        hit += 1
    if not hit:
        raise HookError('%s: no byte read of +8/+9 in 0x%08X..+%d' % (h.hid, va, n))
    return hit


def load_bases(out):
    with open(os.path.join(out, 'dense_layout.json')) as f:
        return {k: int(v, 16) for k, v in json.load(f).items()}


def shard_of(out, mod, va, kind):
    pat = re.compile(r'^void sub_%08X\(void\) \{' % va, re.M) if kind in ('entry', 'top') else '/* 0x%08X: ' % va
    for fn in sorted(glob.glob(os.path.join(out, mod, 'recomp_*.c'))):
        with open(fn) as f:
            src = f.read()
        if (pat.search(src) if kind in ('entry', 'top') else pat in src):
            return fn
    raise HookError('%s: 0x%08X not in any %s shard' % (mod, va, mod))


def add_prelude(lines):
    for i, line in enumerate(lines):
        if marker(PRELUDE_ID) in line:
            end = next((j for j in range(i + 1, len(lines)) if 'sc3k-hook:prelude-end' in lines[j]), None)
            if end is None:
                raise HookError('hook prelude has no end marker')
            current = lines[i : end + 1]
            updated = PRELUDE.rstrip('\n').split('\n')
            if current == updated:
                return 0
            lines[i : end + 1] = updated
            return 1
    for i, l in enumerate(lines):
        if l.strip() == '#include "recomp_funcs.h"':
            lines[i + 1:i + 1] = PRELUDE.rstrip('\n').split('\n')
            return 1
    raise HookError('no #include "recomp_funcs.h" to put the hook prelude after')


def apply_hooks(out, verify=False, log=print):
    """Apply (or with verify, check) every hook. Returns (applied_now, already_applied, files_touched)."""
    bases = load_bases(out)
    hooks = all_hooks()
    ids = [h.hid for h in hooks]
    if len(ids) != len(set(ids)):
        raise HookError('duplicate hook ids')
    files, plan = {}, []
    for h in hooks:
        if h.mod not in bases:
            raise HookError('%s: module %s not in dense_layout.json' % (h.hid, h.mod))
        va = h.va(bases)
        fn = shard_of(out, h.mod, va, h.kind)
        if fn not in files:
            with open(fn) as f:
                files[fn] = f.read().split('\n')
        plan.append((h, va, fn))
    now = done = reads = 0
    preludes = sum(add_prelude(lines) for lines in files.values())
    for h, va, fn in plan:
        r = apply_one(files[fn], h, va)
        if h.kind == 'anchor_read':
            reads += r if r else sum(l.count(marker(h.hid)) for l in files[fn])
        now, done = now + (1 if r else 0), done + (0 if r else 1)
    if reads != ANCHOR_READ_COUNT:
        raise HookError('anchor16: %d byte reads widened, expected %d' % (reads, ANCHOR_READ_COUNT))
    if verify:
        if now or preludes:
            raise HookError('%d hook(s) not applied yet' % (now + preludes))
        log('[hooks] verify: all %d hooks applied in %d shard(s)' % (len(hooks), len(files)))
        return 0, done, sorted(files)
    for fn, lines in files.items():
        new = '\n'.join(lines)
        with open(fn) as f:
            if f.read() == new:
                continue
        with open(fn, 'w', newline='\n') as f:
            f.write(new)
    log('[hooks] %d hooks: %d applied now, %d already applied, %d shard(s)' % (len(hooks), now, done, len(files)))
    return now, done, sorted(files)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', default=os.path.join(ROOT, 'work', 'lifted'))
    ap.add_argument('--verify', action='store_true', help='fail unless every hook is applied; write nothing')
    ap.add_argument('--print-prelude', action='store_true', help='print the prototypes put into hooked shards')
    ap.add_argument('--list', action='store_true', help='print each touched shard, one per line')
    a = ap.parse_args()
    if a.print_prelude:
        sys.stdout.write(PRELUDE)
        return 0
    try:
        _, _, files = apply_hooks(a.out, verify=a.verify, log=(lambda s: None) if a.list else print)
    except HookError as e:
        print('[hooks] FAILED: %s' % e, file=sys.stderr)
        return 1
    if a.list:
        print('\n'.join(files))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
