r"""Offline checks of the text merge: string tables (.le_strings) and strings files (.strings.txt) of mods.

    python tests/strings_tests.py <loader.dll> <bin dir> <copy of the game folder> <work dir>

<copy of the game folder>: packfiles (a junction is fine, only read) and an EMPTY or missing mods folder; <bin dir>:
build\offline (runner.exe + the stand-in LimitAdjuster.asi, made by `build.bat selftest`). After every change each language
must have exactly the game's texts plus the expected ones, looked up like the game does in the files it would load, and a
merge from nothing must give the same files and the same log. The text memory reported to the Limit Adjuster (or warned
about without it) is worked out here again from the files the game would load.
"""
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
TABLES = 'static hud activity diversion mission menu multiplayer customize subtitle platform_pc patch0 dlc1 dlc2 dlc3'.split()
LANGS = 'cz de es fr it nl pl ru us'.split()
failures = []


def key_id(key):
    return zlib.crc32(key.lower().encode(), 0xFFFFFFFF) ^ 0xFFFFFFFF


def parse(d):
    """[(id, text)] in the order the game searches a bucket"""
    magic, version, buckets, count = struct.unpack_from('<IHHI', d)
    assert (magic, version) == (0xA84C7F73, 1) and buckets & (buckets - 1) == 0
    out = []
    for b in range(buckets):
        n, at = struct.unpack_from('<2I', d, 12 + 8 * b)
        for i in range(n):
            e = struct.unpack_from('<I', d, at + 4 * i)[0]
            end = e + 4
            while d[end:end + 2] != b'\0\0':
                end += 2
            sid = struct.unpack_from('<I', d, e)[0]
            assert sid & (buckets - 1) == b
            out.append((sid, d[e + 4:end].decode('utf-16le', 'surrogatepass')))
    assert len(out) == count
    return out


def build(texts, buckets=8):
    """texts: {key or id: text} or a list of pairs"""
    pairs = [(key_id(k) if isinstance(k, str) else k, t) for k, t in (texts.items() if isinstance(texts, dict) else texts)]
    lists, blob, start = [[] for _ in range(buckets)], b'', 12 + 8 * buckets + 4 * len(pairs)
    for sid, t in pairs:
        lists[sid & (buckets - 1)].insert(0, start + len(blob))
        blob += struct.pack('<I', sid) + t.encode('utf-16le', 'surrogatepass') + b'\0\0'
    head, offsets, at = struct.pack('<IHHI', 0xA84C7F73, 1, buckets, len(pairs)), b'', 12 + 8 * buckets
    for li in lists:
        head += struct.pack('<2I', len(li), at if li else 0xFFFFFFFF)
        offsets += struct.pack(f'<{len(li)}I', *li)
        at += 4 * len(li)
    return head + offsets + blob


def lookup(files, lang):
    """what the game finds: the first hit, table by table"""
    out = {}
    for t in TABLES:
        for sid, text in parse(files[f'{t}_{lang}.le_strings']):
            out.setdefault(sid, text)
    return out


def read_game():
    files = {}
    for p in ('misc', 'patch_compressed', 'dlc1', 'dlc2', 'dlc3'):       # later ones win, like in the game
        for n, d in vpp_tool.read_pack(os.path.join(GAME, 'packfiles', 'pc', 'cache', p + '.vpp_pc'))[1]:
            if n.lower().endswith('.le_strings') or n.lower().startswith('charlist_'):
                files[n.lower()] = d
    return files


def text_memory(files):
    """bytes of the language that needs most, like the game puts them into its two pools: (own tables, DLC tables)"""
    most = [0, 0]
    for la in LANGS:
        at = 0
        for t in TABLES[:11]:
            at = -(-at // 16) * 16 + len(files[f'{t}_{la}.le_strings'])
        at = -(-at // 16) * 16 + 4 * int(re.search(rb'count=(\d+)', files[f'charlist_{la}.dat'])[1])
        most = [max(most[0], at), max(most[1], sum(len(files[f'{t}_{la}.le_strings']) for t in TABLES[11:]))]
    return most


ROOM = (0x110000, 0xC800)       # of the game
FILES = read_game()
TEXTS = {la: lookup(FILES, la) for la in LANGS}


def run(out, name, alone):
    log, calls = os.path.join(WORK, name + '.log'), os.path.join(WORK, name + '.calls')
    if os.path.exists(calls):
        os.remove(calls)
    code = subprocess.call([os.path.join(BIN, 'runner.exe'), DLL, 'OfflineFallbackTest' if alone else 'OfflineMergeTest', GAME, out, log,
                            '-' if alone else os.path.join(BIN, 'LimitAdjuster.asi')], stdout=subprocess.DEVNULL,
                           env=dict(os.environ, FAKE_ADJUSTER_LOG=calls))
    pack = os.path.join(out, 'patch_mods.vpp_pc')
    return code, open(log, errors='replace').read(), open(pack, 'rb').read() if os.path.exists(pack) else b''


def lines(text):
    text = text.replace(os.path.join(WORK, 'inc'), '').replace(os.path.join(WORK, 'full'), '').split('to mount')[0]
    return [li for li in text.splitlines() if re.search(r'string|CONFLICT|WARNING|NOTE|^    ', li) and
            not re.search(r'^  strings took|since the last merge|^    (new|changed|gone) since', li)]


def check(name, want, log=(), no_log=(), stored=None, alone=False, hit=None, steps=None, memory=None):
    """want: {language, or '*' for all: {key or id: text}}, everything else as in the game; stored: files in the merged pack;
    memory: which of the two text memories must be too small, [] = none, [False] = the game's own, [True] = the DLCs'"""
    bad = []
    full = os.path.join(WORK, 'full')
    shutil.rmtree(full, ignore_errors=True)
    code, text, pack = run(os.path.join(WORK, 'inc'), 'inc', alone)
    code2, text2, pack2 = run(full, 'full', alone)
    if code or code2:
        bad.append(f'exit codes {code} {code2}')
    if pack != pack2:
        bad.append('differs from a merge from nothing')
    if lines(text) != lines(text2):
        bad.append('the log differs from a merge from nothing')
    merged = os.path.join(WORK, 'inc', 'patch_mods.vpp_pc')
    merged = {n.lower(): d for n, d in vpp_tool.read_pack(merged)[1]} if pack else {}
    used = dict(FILES)
    for m in sorted(os.listdir(MODS), key=str.lower, reverse=True):
        p = os.path.join(MODS, m)
        if m.lower() in ('strings', 'load_order.txt'):
            continue
        if os.path.isdir(p):
            p = os.path.join(WORK, 'inc', m + '.vpp_pc')
        used.update({n.lower(): d for n, d in reversed(vpp_tool.read_pack(p)[1])})
    used.update(merged)
    for la in LANGS:
        try:
            got = lookup(used, la)
        except (AssertionError, struct.error) as e:
            bad.append(f'{la}: a table is broken {e!r}')
            continue
        exp = dict(TEXTS[la])
        for part in ('*', la):
            exp.update({key_id(k) if isinstance(k, str) else k: t for k, t in want.get(part, {}).items()})
        wrong = [(f'{i:08X}', got.get(i), exp.get(i)) for i in sorted(set(got) | set(exp)) if got.get(i) != exp.get(i)]
        if wrong:
            bad.append(f'{la}: {len(wrong)} text(s) wrong (id, is, should be): {wrong[:3]!a}')
    want_memory = []
    for what, need, room in zip(('text memory', 'DLC text memory'), text_memory(used), ROOM):
        if need > room:
            want_memory.append(f'{what}: {need} needed, the game has room for {room}' if alone else f'{what} {need}')
    calls = os.path.join(WORK, 'inc.calls')
    got = re.findall(r'WARNING: ((?:DLC )?text memory: .*)', text) if alone else \
        re.findall(r'^Need ((?:DLC )?text memory \d+)', open(calls).read() if os.path.exists(calls) else '', re.M)
    if got != want_memory:
        bad.append(f'text memory: {got}, should be {want_memory}')
    if memory is not None and [('DLC' in x) for x in want_memory] != memory:
        bad.append(f'text memory: the test expects {memory}, is {text_memory(used)}')
    if stored is not None and sorted(n for n in merged) != sorted(stored):
        bad.append(f'stored: {sorted(merged)}')
    bad += [f'no log line: {x}' for x in log if x not in text] + [f'log line: {x}' for x in no_log if x in '\n'.join(lines(text))]
    if hit is not None and hit != ('nothing has changed' in text):
        bad.append('hit')
    m = re.search(r'(\d+) of (\d+) merge steps', text)
    if steps is not None and (not m or int(m[1]) != steps):
        bad.append(f'steps done: {m and m[0]}')
    print('FAILED' if bad else 'ok    ', ('alone: ' if alone else '') + name, flush=True)
    for b in bad:
        print('        ' + b)
    if bad:
        failures.append(name)
        print('\n'.join('          ' + ascii(x) for x in lines(text)))
    return text


def put(m, *files):
    vpp_tool.write_pack(os.path.join(MODS, m + '.vpp_pc'), [(n, d if isinstance(d, bytes) else d.encode()) for n, d in files])


def drop(*mods):
    for m in mods:
        p = os.path.join(MODS, m)
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p + '.vpp_pc')


def loose(name, text):
    os.makedirs(os.path.join(MODS, 'strings'), exist_ok=True)
    with open(os.path.join(MODS, 'strings', name), 'wb') as f:
        f.write(text.encode())


def scenarios(alone=False):
    shutil.rmtree(MODS, ignore_errors=True)
    shutil.rmtree(os.path.join(WORK, 'inc'), ignore_errors=True)
    os.makedirs(MODS)

    def c(name, *a, **k):
        return check(name, *a, alone=alone, **k)

    static, hud = parse(FILES['static_us.le_strings']), parse(FILES['hud_us.le_strings'])
    A, B, C = static[0][0], static[1][0], static[2][0]          # in static
    H = hud[0][0]                                               # in hud
    assert all(i in TEXTS[la] for i in (A, B, C, H) for la in LANGS)
    all_static = [f'static_{la}.le_strings' for la in LANGS]
    put('zz_other', ('zz.txt', 'x'))
    c('no texts', {}, stored=[])

    # copies of a game table
    put('a_mod', ('static_us.le_strings', build({A: 'a1'})))
    c('partial table', {'us': {A: 'a1'}}, ['1 text(s) changed, 0 new, 0 as in the game, 1088 of the game\'s not in it, kept'], ['CONFLICT'],
      ['static_us.le_strings'])
    c('nothing changed', {'us': {A: 'a1'}}, hit=True)
    put('zz_other', ('zz.txt', 'y'))
    c('another mod changed: no merge', {'us': {A: 'a1'}}, steps=0)
    put('b_mod', ('static_us.le_strings', build({**dict(static), B: 'b2'}, 128)))
    c('two mods with the same table', {'us': {A: 'a1', B: 'b2'}}, no_log=['CONFLICT'], stored=['static_us.le_strings'])
    put('b_mod', ('STATIC_US.le_strings', build({**dict(static), A: 'b1', B: 'b2'}, 128)))
    c('two mods change one text', {'us': {A: 'a1', B: 'b2'}},
      [f'CONFLICT id {A:08X}: a_mod.vpp_pc:static_us.le_strings wins over b_mod.vpp_pc:STATIC_US.le_strings, "a1" over "b1"'])
    drop('a_mod')
    c('first mod removed', {'us': {A: 'b1', B: 'b2'}}, no_log=['CONFLICT', 'a_mod'])
    drop('b_mod')
    c('second mod removed', {}, stored=[], no_log=['string'])
    put('a_mod', ('static_us.le_strings', FILES['static_us.le_strings']))
    put('b_mod', ('static_us.le_strings', build({C: 'c'})))
    c('unchanged copy does not hide another mod\'s change', {'us': {C: 'c'}}, ['0 text(s) changed, 0 new, 1089 as in the game'], ['CONFLICT'])
    drop('b_mod')
    c('an unchanged copy', {}, ['a_mod.vpp_pc:static_us.le_strings used as it is'], stored=[])
    put('a_mod', ('static_us.le_strings', build({**dict(static), A: 'a', 'NEW': 'n'}, 128)))
    c('a whole table alone', {'*': {'NEW': 'n'}, 'us': {A: 'a'}}, stored=[f for f in all_static if '_us' not in f])
    put('b_mod', ('static_us.le_strings', build({B: 'b'})))
    c('a whole table and a partial one', {'*': {'NEW': 'n'}, 'us': {A: 'a', B: 'b'}}, stored=all_static)
    drop('b_mod')
    put('a_mod', ('static_us.le_strings', build({**dict(static), A: 'a'}, 128)), ('static_us.le_strings', build({A: 'x'})))
    c('a whole table and a partial one in one mod', {'us': {A: 'a'}}, ['CONFLICT'], stored=['static_us.le_strings'])
    put('a_mod', ('static_de.le_strings', build({A: 'Gr\u00fc\u00dfe \U0001F600'})), ('hud_us.le_strings', build({H: 'h', 'NEW_HUD': 'n', A: 'moved'})))
    c('new text in a copy, and one the game has elsewhere', {'*': {'NEW_HUD': 'n'}, 'de': {A: 'Gr\u00fc\u00dfe \U0001F600'}, 'us': {H: 'h', A: 'moved'}},
      stored=['static_us.le_strings', 'static_de.le_strings'] + [f'hud_{la}.le_strings' for la in LANGS])
    put('a_mod', ('static_us.le_strings', build([(A, 'old'), (B, 'b'), (A, 'new')])))
    c('one text twice in a table', {'us': {A: 'new', B: 'b'}})
    put('a_mod', ('static_us.le_strings', build({A: 'one'})), ('static_us.le_strings', build({A: 'two', B: 'b'})))
    c('one table twice in a mod', {'us': {A: 'one', B: 'b'}}, ['static_us.le_strings #1 wins over a_mod.vpp_pc:static_us.le_strings #2'])
    many = {i: 'x' for i, _ in static[:50]}
    put('a_mod', ('static_us.le_strings', build(many)))
    put('b_mod', ('static_us.le_strings', build({i: 'y' for i in many})))
    text = c('many conflicts', {'us': many}, ['CONFLICT 30 more text(s): a_mod.vpp_pc:static_us.le_strings wins over b_mod.vpp_pc:static_us.le_strings'])
    if text.count('CONFLICT id') != 20:
        failures.append('many conflicts: number of lines')
        print('FAILED', failures[-1])
    drop('b_mod')

    # own tables, missing languages
    put('a_mod', ('mymod_us.le_strings', build({'MY_KEY': 'mine', A: 'a', H: 'h'})))
    c('own table, only US', {'*': {'MY_KEY': 'mine'}, 'us': {A: 'a', H: 'h'}}, ['2 text(s) changed, 1 new'], ['NOTE'], all_static + ['hud_us.le_strings'])
    put('a_mod', ('mymod_us.le_strings', build({'MY_KEY': 'mine', 'KEY2': 'two', A: 'a'})), ('MyMod_DE.le_strings', build({'MY_KEY': 'meins'})))
    c('own table in two languages', {'*': {'MY_KEY': 'mine', 'KEY2': 'two'}, 'de': {'MY_KEY': 'meins'}, 'us': {A: 'a'}})
    put('b_mod', ('other_fr.le_strings', build({'MY_KEY': 'le mien', B: 'b fr'})))
    own = {'*': {'MY_KEY': 'mine', 'KEY2': 'two'}, 'de': {'MY_KEY': 'meins'}, 'us': {A: 'a'}, 'fr': {'MY_KEY': 'le mien', B: 'b fr'}}
    c('translation from another mod', own, no_log=['CONFLICT'])
    drop('a_mod')
    c('own table without US', {'fr': {'MY_KEY': 'le mien', B: 'b fr'}}, ['NOTE: 1 new text(s) of b_mod.vpp_pc:other_fr.le_strings have no us text'])
    put('b_mod', ('other_jp.le_strings', build({'K': 'x'})), ('dlc1_jp.le_strings', build({'K': 'x'})), ('other.le_strings', build({'K': 'x'})),
        ('platform_ps3_us.le_strings', build({A: 'x'})))
    c('names that can\'t be used', {}, ['other_jp.le_strings: the game has no [jp] strings', 'dlc1_jp.le_strings: the game has no [jp] strings',
                                       'other.le_strings ignored: the name must end in', 'platform_ps3_us.le_strings ignored: the game never loads'], stored=[])

    # damaged files
    good = build({A: 'a', 'MY_KEY': 'k'})
    for what, d in (('cut off', good[:-5]), ('empty', b''), ('garbage', bytes(range(256)) * 9), ('wrong version', good[:4] + b'\2' + good[5:]),
                    ('text outside of the file', good[:-2]), ('huge bucket', good[:12] + b'\xff\xff\xff\x3f' + good[16:])):
        put('b_mod', ('static_us.le_strings', d), ('mymod_us.le_strings', d))
        c('damaged file, ' + what, {}, ['WARNING: b_mod.vpp_pc:static_us.le_strings can\'t be used', 'WARNING: b_mod.vpp_pc:mymod_us.le_strings can\'t be used'],
          stored=['static_us.le_strings'])
    put('c_mod', ('static_us.le_strings', good))
    c('damaged file and a good one', {'*': {'MY_KEY': 'k'}, 'us': {A: 'a'}}, ['WARNING'], ['CONFLICT'])
    drop('b_mod', 'c_mod')

    # together with strings files
    put('a_mod', ('static_us.le_strings', build({A: 'table', B: 'b'})), ('mymod_us.le_strings', build({'MY_KEY': 'table', 'KEY2': 'two'})),
        ('a.strings.txt', 'MY_KEY = file\n'))
    one = {'*': {'MY_KEY': 'file', 'KEY2': 'two'}, 'us': {A: 'table', B: 'b'}}
    c('table and strings file of one mod', one, no_log=['CONFLICT'])
    put('b_mod', ('b.strings.txt', 'KEY2 = later\nMY_KEY = lost\n'))
    two = {'*': {'MY_KEY': 'file', 'KEY2': 'later'}, 'us': {A: 'table', B: 'b'}}
    c('strings file of a later mod', two, ['CONFLICT KEY2: b_mod.vpp_pc:b.strings.txt line 1 wins over a_mod.vpp_pc:mymod_us.le_strings',
                                          'CONFLICT MY_KEY: a_mod.vpp_pc:a.strings.txt line 1 wins over b_mod.vpp_pc:b.strings.txt line 2'])
    loose('mine.txt', '[us]\nMY_KEY = loose\n')
    c('loose strings file first', {**two, 'us': {A: 'table', B: 'b', 'MY_KEY': 'loose'}})
    shutil.rmtree(os.path.join(MODS, 'strings'))
    drop('b_mod')
    c('back to one mod', one)
    drop('a_mod')

    # strings files for one language
    put('a_mod', ('t_en.strings.txt', 'T1 = one\nT2 = two\n'), ('t_DE.strings.txt', '\ufeffT1 = eins\n[fr]\nT1 = un\n[default]\nT2 = zwei\n'))
    split = {'*': {'T1': 'one', 'T2': 'two'}, 'de': {'T1': 'eins', 'T2': 'zwei'}, 'fr': {'T1': 'un'}}
    c('one strings file per language', split, no_log=['NOTE', 'CONFLICT'], stored=all_static)
    put('a_mod', ('t_us.strings.txt', '[us]\nT1 = one\n[en]\nT2 = two\n'), ('t_de.strings.txt', 'T1 = eins\nT2 = zwei\n[fr]\nT1 = un\n'))
    c('_us and [en]', split, no_log=['NOTE', 'CONFLICT'])
    put('a_mod', ('t_jp.strings.txt', 'T1 = jp\n'), ('t_hd.strings.txt', 'T2 = two\n'), ('name.strings.txt', 'T3 = three\n'))
    c('no language of the game', {'*': {'T2': 'two', 'T3': 'three'}}, ['t_jp.strings.txt line 1: the game has no [jp] strings', 'NOTE: a_mod.vpp_pc:t_hd.strings.txt'],
      ['NOTE: a_mod.vpp_pc:name'])
    loose('own_de.txt', 'T2 = zwei\n')
    c('loose file for one language', {'*': {'T2': 'two', 'T3': 'three'}, 'de': {'T2': 'zwei'}})
    shutil.rmtree(os.path.join(MODS, 'strings'))
    drop('a_mod')
    put('a_mod', ('t_de.strings.txt', f'T1 = eins\n'), ('t_us.le_strings', build({'T1': 'one', A: 'a'})))
    c('US table and a German strings file', {'*': {'T1': 'one'}, 'de': {'T1': 'eins'}, 'us': {A: 'a'}}, no_log=['CONFLICT'])
    drop('a_mod')

    # a loose folder
    os.makedirs(os.path.join(MODS, 'folder', 'de'))
    for n, d in (('static_us.le_strings', build({A: 'f'})), (r'de\static_de.le_strings', build({A: 'g'}))):
        with open(os.path.join(MODS, 'folder', n), 'wb') as f:
            f.write(d)
    c('loose folder', {'us': {A: 'f'}, 'de': {A: 'g'}})
    drop('folder')
    c('all removed', {}, stored=[], no_log=['string'], memory=[])

    # more text than the game has room for
    new = {f'BIG_{i:04}': f'{i:04} ' + 'long text ' * 10 for i in range(1700)}     # 218 bytes each in the file, plus 4 in the list
    put('a_mod', ('big_us.le_strings', build(dict(list(new.items())[:1000]), 128)))
    c('200 KB of new texts fit', {'*': dict(list(new.items())[:1000])}, memory=[])
    put('a_mod', ('big_us.le_strings', build(new, 128)))
    c('370 KB of new texts don\'t', {'*': new}, memory=[False])
    c('370 KB, nothing changed', {'*': new}, hit=True, memory=[False])
    put('zz_other', ('zz.txt', 'z'))
    c('370 KB, another mod changed', {'*': new}, steps=0, memory=[False])
    put('a_mod', ('big_us.le_strings', build(dict(list(new.items())[:1000]), 128)))
    c('fits again', {'*': dict(list(new.items())[:1000])}, memory=[])
    # us 1.09 MB, de over it
    put('a_mod', ('big_de.strings.txt', '\n'.join(f'{k} = {t}' for k, t in new.items())))
    c('only German doesn\'t fit', {'de': {k: t.strip() for k, t in new.items()}}, memory=[False])
    # the DLC tables: to the byte
    dlc = dict(parse(FILES['dlc1_de.le_strings']))
    first = next(iter(dlc))
    free = ROOM[1] - sum(len(FILES[f'dlc{i}_de.le_strings']) for i in (1, 2, 3))
    for more, over in ((free // 2, []), (free // 2 + 1, [True])):
        longer = dlc[first] + 'x' * more
        put('a_mod', ('dlc1_de.le_strings', build({first: longer})))
        c(f'German DLC text {more} characters longer', {'de': {first: longer}}, memory=over)
    put('b_mod', ('big_us.le_strings', build(new, 128)))
    c('both text memories', {'*': new, 'de': {first: longer}}, memory=[False, True])
    drop('a_mod', 'b_mod')
    c('no texts again', {}, stored=[], no_log=['string'], memory=[])
    drop('zz_other')


def main():
    if os.path.isdir(MODS) and os.listdir(MODS) and not os.path.exists(os.path.join(MODS, 'zz_other.vpp_pc')):
        raise SystemExit('the mods folder of the copy must be empty: ' + MODS)
    os.makedirs(WORK, exist_ok=True)
    scenarios()
    scenarios(True)
    print('FAILED: ' + ', '.join(failures) if failures else 'all ok')
    return bool(failures)


if __name__ == '__main__':
    sys.exit(main())
