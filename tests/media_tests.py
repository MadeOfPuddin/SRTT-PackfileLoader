r"""Offline checks of the banks with audio (*_media.bnk_pc / .mbnk_pc), merged sound by sound.

    python tests/media_tests.py <loader.dll> <bin dir> <copy of the game folder> <work dir>

<copy of the game folder>: packfiles (a junction is fine, only read) and an EMPTY or missing mods folder; <bin dir>:
build\offline (runner.exe + the stand-in LimitAdjuster.asi, made by `build.bat selftest`). After every change: the bank
the game would use must hold exactly the expected audio per sound id, the table in soundboot must fit it, nothing may be
stored that isn't needed, and a merge from nothing must give the same.
"""
import ctypes
import ctypes.wintypes as w
import glob
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, 'tools'), ROOT]
import vpp_tool  # noqa: E402

DLL, BIN, GAME, WORK = [os.path.abspath(a) for a in sys.argv[1:5]]
MODS = os.path.join(GAME, 'mods')
failures = []
SECTORS = 0x10000        # how far the stand-in for the adjuster says a bank can be filled (x 2048 bytes)
BANK, SMALL, HUGE = 'wep_decker_sword_media', 'gp_intro_media', 'radio_misc_media'      # SMALL: no table in soundboot


class PMC(ctypes.Structure):
    _fields_ = [('cb', w.DWORD), ('pf', w.DWORD)] + [(n, ctypes.c_size_t) for n in 'peakws ws qpp qp qnpp qnp pagefile peakpagefile'.split()]


def align(x):
    return (x + 0x7FF) & ~0x7FF


def build(sounds, bank_id=1, step=0x800):
    """sounds: {id: (lead, audio)}; -> bank, table"""
    pos, entries, body = 0x1C + 16 * len(sounds), [], b''
    base = pos
    for i, (lead, audio) in sounds.items():
        start = (pos + step - 1) // step * step
        entries.append(struct.pack('<4I', i, start, len(lead), len(audio)))
        body += b'\0' * (start - pos) + lead + audio
        pos = start + len(lead) + len(audio)
    head = b'VWSBPC  ' + struct.pack('<5I', 0, 0x10002, bank_id, 0x2C + 16 * len(sounds), len(sounds)) + b''.join(entries)
    assert len(head) == base
    return head + body + b'\0' * (align(pos) - pos), head


def parse(d):
    assert d[:8] == b'VWSBPC  '
    zero, version, bank_id, size, n = struct.unpack_from('<5I', d, 8)
    assert (zero, version, size) == (0, 0x10002, 0x2C + 16 * n)
    sounds, head = {}, d[:0x1C + 16 * n]
    for i in range(n):
        sid, off, lead, size = struct.unpack_from('<4I', d, 0x1C + 16 * i)
        assert sid not in sounds and off % 0x800 == 0 and off >> 11 < SECTORS and off + lead + size <= len(d)
        sounds[sid] = (d[off:off + lead], d[off + lead:off + lead + size])
    return sounds, head


def pack_files(path, want):
    """only the wanted files (lower names) of a packfile"""
    with open(path, 'rb') as f:
        h = f.read(0x170)
        flags, _, n, _, dsz, nsz = struct.unpack_from('<6I', h, 0x14C)
        f.seek(0x800)
        d = f.read(dsz)
        no = align(0x800 + dsz)
        f.seek(no)
        names = f.read(nsz)
        do, out = align(no + nsz), {}
        whole = None
        if flags & 3 == 3:
            f.seek(do)
            whole = zlib.decompressobj().decompress(f.read())
        for i in range(n):
            a, _, off, size, _, _ = struct.unpack_from('<6I', d, i * 24)
            name = names[a:names.index(b'\0', a)].decode('latin1').lower()
            if name in want or not want:
                if whole is not None:
                    out[name] = whole[off:off + size]
                elif not flags & 1:
                    f.seek(do + off)
                    out[name] = f.read(size)
        return out


def game_file(name):
    for p in sorted(glob.glob(os.path.join(GAME, 'packfiles', 'pc', 'cache', '*.vpp_pc'))):
        got = pack_files(p, {name})
        if name in got:
            return got[name]


def write_compressed(path, files):
    names, d, data, plain = b'', b'', b'', 0
    for n, b in files:
        z = zlib.compress(b)
        d += struct.pack('<6I', len(names), 0, plain, len(b), len(z), 0)
        names += n.encode() + b'\0'
        plain = align(plain + len(b))
        data += z + b'\0' * (align(len(z)) - len(z))
    pad = lambda x: x + b'\0' * (align(len(x)) - len(x))
    total = 0x800 + align(len(d)) + align(len(names)) + len(data)
    head = struct.pack('<2I', 0x51890ACE, 6).ljust(0x14C, b'\0') + struct.pack('<8I', 1, 0, len(files), total, len(d), len(names), plain, len(data))
    open(path, 'wb').write(pad(head) + pad(d) + pad(names) + data)


def run(out, name, alone):
    log = os.path.join(WORK, name + '.log')
    p = subprocess.Popen([os.path.join(BIN, 'runner.exe'), DLL, 'OfflineFallbackTest' if alone else 'OfflineMergeTest', GAME, out, log,
                          '-' if alone else os.path.join(BIN, 'LimitAdjuster.asi')], stdout=subprocess.PIPE,
                         env=dict(os.environ, FAKE_ADJUSTER_LOG=os.path.join(WORK, name + '.calls'), FAKE_MEDIA_SECTORS=str(SECTORS)))
    p.communicate()
    c = PMC()
    c.cb = ctypes.sizeof(c)
    ctypes.windll.psapi.GetProcessMemoryInfo(w.HANDLE(int(p._handle)), ctypes.byref(c), c.cb)
    pack = os.path.join(out, 'patch_mods.vpp_pc')
    return p.returncode, open(log, errors='replace').read(), pack_files(pack, set()) if os.path.exists(pack) else {}, c.peakpagefile / 1e6


def check(name, want=None, log=(), stored=None, bank=BANK, no_log=(), alone=False, peak=None, steps=None, hit=None, missing_ok=False):
    """want: {id: (lead, audio)} the game must end up with (None: not looked at); stored: which files the merged pack must have"""
    bad = []
    inc, full = os.path.join(WORK, 'inc'), os.path.join(WORK, 'full')
    shutil.rmtree(full, ignore_errors=True)
    code, text, got, mem = run(inc, 'inc', alone)
    code2, text2, got2, _ = run(full, 'full', alone)
    if code or code2:
        bad.append(f'exit codes {code} {code2}')
    if got != got2:
        bad.append('differs from a merge from nothing')
    lines = lambda t: [l for l in t.replace(inc, '').replace(full, '').split('to mount')[0].splitlines()
                       if re.search(r'media|sound|CONFLICT|^      ', l) and 'since the last merge' not in l]
    if lines(text) != lines(text2):
        bad.append('the log differs from a merge from nothing')
    if want is not None:
        mods = [m for m in sorted(os.listdir(MODS), key=str.lower)]
        def used(f):
            if f in got:
                return got[f]
            for m in mods:
                p = os.path.join(MODS, m)
                if os.path.isdir(p):
                    p = os.path.join(inc, m + '.vpp_pc')
                h = pack_files(p, {f})
                if f in h:
                    return h[f]
            return game_file(f)
        data = used(bank + '.bnk_pc')
        try:
            sounds, head = parse(data)
        except AssertionError:
            bad.append('the bank is broken')
            sounds, head = {}, b''
        if sounds != want:
            bad.append(f'{len(sounds)} sounds, {len(want)} expected; different: {[i for i in set(sounds) | set(want) if sounds.get(i) != want.get(i)][:5]}')
        if game_file(bank + '.mbnk_pc') is not None and used(bank + '.mbnk_pc') != head:
            bad.append('the table in soundboot doesn\'t fit the bank')
    if stored is not None and sorted(got) != sorted(stored):
        bad.append(f'stored: {sorted(got)}')
    bad += [f'no log line: {l}' for l in log if l not in text] + [f'log line: {l}' for l in no_log if l in '\n'.join(lines(text))]
    if peak and mem > peak:
        bad.append(f'{mem:.0f} MB of memory')
    m = re.search(r'(\d+) of (\d+) merge steps', text)
    if steps is not None and (not m or int(m[1]) != steps):
        bad.append(f'steps done: {m and m[0]}')
    if hit is not None and hit != ('nothing has changed' in text):
        bad.append('hit')
    print('FAILED' if bad else 'ok    ', name, f'({mem:.0f} MB)', flush=True)
    for b in bad:
        print('        ' + b)
    if bad:
        failures.append(name)
        print('\n'.join('          ' + l for l in lines(text)))
    return text


def put(m, *files):
    vpp_tool.write_pack(os.path.join(MODS, m + '.vpp_pc'), list(files))


def drop(*mods):
    for m in mods:
        p = os.path.join(MODS, m)
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p + '.vpp_pc')


def scenarios(alone=False):
    B, T = BANK + '.bnk_pc', BANK + '.mbnk_pc'
    shutil.rmtree(MODS, ignore_errors=True)
    shutil.rmtree(os.path.join(WORK, 'inc'), ignore_errors=True)
    os.makedirs(MODS)

    def c(name, *a, **k):
        return check(('alone: ' if alone else '') + name, *a, alone=alone, **k)
    game, table = parse(game_file(B))
    assert game_file(T) == table
    ids = list(game)
    new = lambda mark, n=3000: (b'', b'RIFF' + mark * n)
    lead = lambda mark: (b'DMAV' + mark * 0x7FC, b'RIFF' + mark * 5000)
    full = lambda extra: build({**game, **extra})
    put('zz_other', ('zz.txt', b'x'))

    # one whole copy: used as it is
    b, t = full({901: new(b'A')})
    put('a_mod', (B, b), (T, t))
    c('one whole bank with its table', {**game, 901: new(b'A')}, [f'{B} taken whole from a_mod.vpp_pc: {len(game) + 1} sound(s), 1 of them new'], [])
    # two mods adding to one bank
    b2, t2 = full({902: lead(b'B')})
    put('b_mod', (B, b2), (T, t2))
    both = {**game, 901: new(b'A'), 902: lead(b'B')}
    c('two mods add to one bank', both, [f'merged {B} from a_mod.vpp_pc, b_mod.vpp_pc', '0 sound(s) changed, 1 added'], [B.lower(), T.lower()], no_log=['CONFLICT'])
    c('nothing changed', both, hit=True)
    put('zz_other', ('zz.txt', b'y'))
    c('another mod changed: the bank is not merged again', both, steps=0)
    # a mod removed again
    drop('a_mod')
    c('first mod removed', {**game, 902: lead(b'B')}, ['taken whole from b_mod.vpp_pc'], [])
    put('a_mod', (B, b), (T, t))
    c('and back', both, stored=[B, T])
    drop('b_mod')
    c('second mod removed', {**game, 901: new(b'A')}, ['taken whole from a_mod.vpp_pc'], [])
    drop('a_mod')
    c('both removed', dict(game), stored=[], no_log=['_media'])

    # partial banks
    pb, pt = build({ids[3]: new(b'C'), 903: lead(b'D')})
    put('a_part', (B, pb))
    part = {**game, ids[3]: new(b'C'), 903: lead(b'D')}
    c('partial bank alone, without the table', part, ['1 sound(s) changed, 1 added, 0 as in the game', 'made to fit'], [B, T])
    put('a_part', (B, pb), (T, pt))
    c('partial bank with its own table', part, stored=[B, T])
    put('b_mod', (B, b2), (T, t2))
    c('partial bank over a whole one', {**part, 902: lead(b'B')}, stored=[B, T], no_log=['CONFLICT'])
    put('a_part', (B, build({ids[0]: game[ids[0]]})[0]))
    c('partial bank with nothing new, over a whole one', {**game, 902: lead(b'B')}, ['0 added, 1 as in the game'], [B, T])
    drop('b_mod')
    c('partial bank with nothing new alone', dict(game), stored=[B])
    put('a_part', (B, build({})[0]))
    c('empty bank', dict(game), stored=[B])
    put('a_part', (B, build({905: new(b'Z')}, step=0x10)[0]))
    c('sounds that don\'t start at a multiple of 2048', {**game, 905: new(b'Z')}, stored=[B, T])
    put('a_part', (B, build({**game, 905: new(b'Z')}, step=0x10)[0]))
    c('the same in a whole bank', {**game, 905: new(b'Z')}, stored=[B, T])
    drop('a_part')

    # conflicts
    put('a_mod', (B, build({ids[1]: new(b'1'), 904: new(b'5')})[0]))
    put('b_mod', (B, build({ids[1]: new(b'2'), 904: new(b'6')})[0]))
    put('c_mod', (B, build({ids[1]: new(b'1'), 904: lead(b'5'), ids[2]: new(b'3')})[0]))
    c('conflicts', {**game, ids[1]: new(b'1'), 904: new(b'5'), ids[2]: new(b'3')},
      [f'CONFLICT sound {ids[1]}: a_mod.vpp_pc and b_mod.vpp_pc have different audio, using a_mod.vpp_pc\'s',
       'CONFLICT sound 904: a_mod.vpp_pc and b_mod.vpp_pc', 'CONFLICT sound 904: a_mod.vpp_pc and c_mod.vpp_pc'],
      no_log=[f'CONFLICT sound {ids[1]}: a_mod.vpp_pc and c_mod.vpp_pc', f'CONFLICT sound {ids[2]}'])
    drop('a_mod')
    c('the winner removed', {**game, ids[1]: new(b'2'), 904: new(b'6'), ids[2]: new(b'3')}, ['using b_mod.vpp_pc\'s'], no_log=['a_mod'])
    drop('b_mod', 'c_mod')
    put('a_mod', (B, full({ids[1]: new(b'1')})[0]))
    put('b_mod', (B, full({ids[1]: new(b'1')})[0]))
    c('two mods with the same bank: the first one\'s is used', {**game, ids[1]: new(b'1')}, ['taken whole from a_mod.vpp_pc'], [T], no_log=['CONFLICT'])
    put('b_mod', (B, full({ids[1]: new(b'2')})[0]))
    c('the first one\'s whole bank wins every conflict', {**game, ids[1]: new(b'1')}, ['taken whole from a_mod.vpp_pc', 'CONFLICT'], [T])
    put('b_mod', (B, full({ids[2]: new(b'2')})[0]))
    c('changes to different sounds in whole banks', {**game, ids[1]: new(b'1'), ids[2]: new(b'2')}, stored=[B, T], no_log=['CONFLICT'])
    drop('b_mod')

    # one of the two files
    put('a_mod', (B, b))
    c('whole bank without its table', {**game, 901: new(b'A')}, [f'{T} made to fit {B} (no mod has it)', 'taken whole'], [T])
    put('b_mod', (T, t2))
    c('its table from another mod', {**game, 901: new(b'A')}, [f'made to fit {B} (b_mod.vpp_pc\'s doesn\'t fit it)'], [T])
    drop('a_mod')
    c('only a table, and it doesn\'t fit the game\'s bank', dict(game), [f'{T} made to fit the game\'s bank'], [T])
    put('b_mod', (T, table))
    c('only the game\'s own table', dict(game), stored=[])
    put('b_mod', (T, b'junk'))
    c('a broken table', dict(game), stored=[T])
    drop('b_mod')

    # banks the game doesn't have, and one without a table in soundboot
    put('a_mod', ('my_new_media.bnk_pc', build({1: new(b'A')}, 7)[0]))
    c('a new bank of one mod', stored=[], log=['my_new_media.bnk_pc taken whole from a_mod.vpp_pc: 1 sound(s), not in the game'])
    put('b_mod', ('My_New_media.bnk_pc', build({2: new(b'B')}, 7)[0]))
    c('a new bank of two mods', {1: new(b'A'), 2: new(b'B')}, ['(not in the game, 2 sounds'], ['my_new_media.bnk_pc'], bank='my_new_media')
    drop('b_mod')
    small = parse(game_file(SMALL + '.bnk_pc'))[0]
    put('a_mod', (SMALL + '.bnk_pc', build({5: new(b'A')})[0]), (SMALL + '.mbnk_pc', build({5: new(b'A')})[1]))
    c('a bank without a table in soundboot', {**small, 5: new(b'A')}, stored=[SMALL + '.bnk_pc'], bank=SMALL)

    # broken banks
    def broken(name, data, why):
        put('a_mod', (B, data))
        c(f'broken bank alone: {name}', log=[f'WARNING: {B} from a_mod.vpp_pc can\'t be used as a media bank: {why}', 'taken whole from a_mod.vpp_pc'], stored=[])
        put('b_mod', (B, build({906: new(b'6')})[0]))
        c(f'broken bank over a good one: {name}', {**game, 906: new(b'6')}, stored=[B, T], log=['WARNING'])
        drop('b_mod')
    broken('cut off in the audio', b[:-0x3000], 'sound')
    broken('cut off in the table', b[:100], 'the list of sounds is cut off')
    broken('something else', b'junk' * 100, 'not a media bank')
    broken('nothing', b'', 'not a media bank')
    twice = bytearray(build({1: new(b'A'), 2: new(b'B')})[0])
    twice[0x2C:0x30] = twice[0x1C:0x20]
    broken('an id twice', bytes(twice), 'sound 1 is in it twice')
    drop('a_mod')

    # packing
    write_compressed(os.path.join(MODS, 'a_mod.vpp_pc'), [(B, pb)])
    c('compressed packfile, partial bank', None, ['1 added'], [B, T], no_log=['WARNING: a_mod'])
    d = run(os.path.join(WORK, 'inc'), 'inc', alone)[2]
    if parse(d[B.lower()])[0] != part:
        failures.append('compressed content')
        print('FAILED compressed content')
    write_compressed(os.path.join(MODS, 'a_mod.vpp_pc'), [(B, b)])
    c('compressed packfile, whole bank: a warning', None, ['WARNING: a_mod.vpp_pc is a compressed packfile', 'taken whole'], [T])
    drop('a_mod')
    for sub, sounds in (('one', {907: new(b'7')}), ('two', {908: new(b'8')})):
        os.makedirs(os.path.join(MODS, 'folder', sub))
        open(os.path.join(MODS, 'folder', sub, B), 'wb').write(build(sounds)[0])
    c('a loose folder with the bank twice', {**game, 907: new(b'7'), 908: new(b'8')}, ['folder.vpp_pc #1', 'folder.vpp_pc #2'], [B, T])
    same = full({907: new(b'7')})[0]
    for sub in ('one', 'two'):
        open(os.path.join(MODS, 'folder', sub, B), 'wb').write(same)
    c('the same bank twice in a folder', {**game, 907: new(b'7')}, stored=[B, T])
    drop('folder')

    # big: memory, and the 128 MB the game can address
    huge = parse(game_file(HUGE + '.bnk_pc'))[0]
    put('a_mod', (HUGE + '.bnk_pc', build({1001: (b'', b'a' * 1000000)})[0]))
    c('a sound added to a bank of 120 MB', {**huge, 1001: (b'', b'a' * 1000000)}, bank=HUGE, peak=100)
    put('b_mod', (HUGE + '.bnk_pc', build({1002: (b'', b'b' * 7500000), 1003: (b'', b'c' * 10)})[0]))
    c('up to the 128 MB', {**huge, 1001: (b'', b'a' * 1000000), 1002: (b'', b'b' * 7500000)},
      ['1 sound(s) LEFT OUT', '1003 (b_mod.vpp_pc)'], bank=HUGE, peak=100)
    drop('a_mod', 'b_mod')
    c('everything removed', dict(game), stored=[])


def raised():
    """an adjuster that raised the 128 MB"""
    global SECTORS
    shutil.rmtree(MODS, ignore_errors=True)
    shutil.rmtree(os.path.join(WORK, 'inc'), ignore_errors=True)
    os.makedirs(MODS)
    B, T = HUGE + '.bnk_pc', HUGE + '.mbnk_pc'
    huge = parse(game_file(B))[0]
    more = {1001: (b'', b'a' * 1000000), 1002: (b'DMAV' + b'l' * 0x3FFC, b'b' * 60000000), 1003: (b'', b'c' * 10), 1004: (b'', b'd' * 90000000), 1005: (b'', b'e' * 77)}
    put('zz_other', ('zz.txt', b'x'))
    put('a_mod', (B, build({i: more[i] for i in (1001, 1002)})[0]))
    put('b_mod', (B, build({i: more[i] for i in (1003, 1004, 1005)})[0]))
    stored = [B, T]
    SECTORS = 0x100000
    c = lambda name, *a, **k: check('raised limit: ' + name, *a, bank=HUGE, peak=100, **k)
    c('two mods take a bank to 270 MB', {**huge, **more}, ['3 added'], stored, no_log=['LEFT OUT'])
    c('nothing changed', {**huge, **more}, hit=True)
    SECTORS = 0x10000
    c('adjuster replaced by an older one: merged again', {**huge, 1001: more[1001], 1002: more[1002]},
      ['3 sound(s) LEFT OUT', 'past 128 MB', 'newest version, raises'], stored, hit=False)
    SECTORS = 0x100000
    c('and back', {**huge, **more}, stored=stored, no_log=['LEFT OUT'], hit=False)
    # a whole bank of more than 128 MB: used as it is, or cut to what the game can use
    drop('a_mod', 'b_mod')
    b, t = build({**huge, **more})
    put('a_mod', (B, b), (T, t))
    c('one mod\'s whole bank of 270 MB', {**huge, **more}, ['taken whole from a_mod.vpp_pc'], [], no_log=['LEFT OUT'])
    SECTORS = 0x10000
    c('the same with an older adjuster', {**huge, 1001: more[1001], 1002: more[1002]}, ['3 sound(s) LEFT OUT'], stored)
    drop('a_mod', 'zz_other')


def main():
    if os.path.isdir(MODS) and os.listdir(MODS) and not os.path.exists(os.path.join(MODS, 'zz_other.vpp_pc')):
        raise SystemExit('the mods folder of the copy must be empty: ' + MODS)
    os.makedirs(WORK, exist_ok=True)
    scenarios()
    scenarios(True)
    raised()
    print('FAILED: ' + ', '.join(failures) if failures else 'all ok')
    return bool(failures)


if __name__ == '__main__':
    sys.exit(main())
