"""Checks of the loader with and without the SRTT Limit Adjuster. Run `build.bat selftest` first.

    python tests/run_boot_tests.py <game dir> <scratch dir> <LimitAdjuster.asi> [mods folder] [older LimitAdjuster.asi]

Each run loads the built plugin into a suspended copy of the real game exe (selftest boot-check; the game itself never
starts), with small made-up mods or, when given, a real mods folder, and checks the patched limits and the log. Without
the adjuster only the packfile count may change, and the mods must fit into what the game leaves free.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'build')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import vpp_tool  # noqa: E402

VANILLA = dict(files=0x8000, packs=27, pool=0xB8000, gpu=0xC20000, gpu2=0xC20000)
GAME = None
MOUNTED_FOR_GOOD = '''voices startup shaders misc_tables misc interface_startup decals effects items vehicles_preload vehicles
sound_turbo skybox interface cutscene_sounds customize_item cutscenes customize_player cutscene_tables sounds_common
characters sounds patch_uncompressed patch_compressed'''.split()


def pool_bytes(path):
    """what a mounted packfile takes of the packfile pool: directory and names, each 16-byte aligned"""
    with open(path, 'rb') as f:
        head = f.read(0x170)
    directory, names = struct.unpack_from('<2I', head, 0x15C)
    return ((directory + 15) & ~15) + ((names + 15) & ~15)


def game_packs(game):
    cache = os.path.join(game, 'packfiles', 'pc', 'cache')
    return [os.path.join(cache, f) for f in os.listdir(cache)
            if f.lower().endswith('.vpp_pc') and (f[:-7].lower() in MOUNTED_FOR_GOOD or f.lower().startswith('dlc'))]


def table(n, tag='Thing'):
    rows = ''.join(f'<{tag}><Name>row_{i}</Name></{tag}>' for i in range(n))
    return f'<root><Table>{rows}</Table></root>'.encode()


def small_mods(mods):
    """a changed price, a loose folder, texts, a small interface peg, a physics file and an animation"""
    shutil.copyfile(os.path.join(ROOT, 'examples', 'example_03a_rim_jobs_cheap', 'shop_names.xtbl'), os.path.join(mods, 'tmp'))
    price = open(os.path.join(mods, 'tmp'), 'rb').read()
    os.remove(os.path.join(mods, 'tmp'))
    vpp_tool.write_pack(os.path.join(mods, 'a_price.vpp_pc'), [('shop_names.xtbl', price)])
    os.makedirs(os.path.join(mods, 'b_folder'))
    with open(os.path.join(mods, 'b_folder', 'new_table.xtbl'), 'wb') as f:
        f.write(table(3))
    vpp_tool.write_pack(os.path.join(mods, 'c_peg.vpp_pc'), [('ui_bms_test.cpeg_pc', b'x' * 64), ('ui_bms_test.gpeg_pc', b'x' * 0x10000)])
    vpp_tool.write_pack(os.path.join(mods, 'd_hair.vpp_pc'), [('test_hair.sim_pc', b'x' * 64), ('test.anim_pc', b'x' * 64)])


def files(mods):
    """animations: one in two mods (the first wins), one without an anim_files entry, one that isn't an SR3 animation;
    cloth physics: one in two mods, one that isn't an SR3 file, two more"""
    def anim(mark):
        return (b'ANIM\x0E' + b'\0' * 0x3B + mark).ljust(0x200, b'\0')
    def sim(mark):
        return b'\2'.ljust(0x1F0, b'\0') + mark.ljust(0x10, b'\0')
    vpp_tool.write_pack(os.path.join(mods, 'a_files.vpp_pc'), [('srtt_test_anim.anim_pc', anim(b'A')), ('srtt_no_entry.anim_pc', anim(b'N')),
                                                              ('srtt_test_sim.sim_pc', sim(b'A'))])
    vpp_tool.write_pack(os.path.join(mods, 'b_files.vpp_pc'), [('SRTT_test_anim.anim_pc', anim(b'B')), ('srtt_bad.anim_pc', b'x' * 0x200),
                                                              ('SRTT_test_sim.sim_pc', sim(b'B')), ('srtt_bad.sim_pc', b'x' * 0x200)])
    vpp_tool.write_pack(os.path.join(mods, 'c_files.vpp_pc'), [('srtt_sim_2.sim_pc', sim(b'2')), ('srtt_sim_3.sim_pc', sim(b'3'))])


def crushing_car(mods):
    """the first mod changes one value of a car, the car itself is in the second"""
    def car(fields):
        return f'<root><Table><Vehicle><Name>test_truck</Name>{fields}</Vehicle></Table></root>'.encode()
    vpp_tool.write_pack(os.path.join(mods, 'a_change.vpp_pc'), [('test_truck_veh.xtbl', car('<Mass>2</Mass>'))])
    vpp_tool.write_pack(os.path.join(mods, 'b_truck.vpp_pc'), [('test_truck_veh.xtbl', car('<Mass>1</Mass><Chassis_Can_Crush>Yes</Chassis_Can_Crush>'))])


PLAYLIST, MUSIC_MENU = b'cell_playlist.vint_doc', b'cell_music_menu.vint_doc'


def game_interface():
    pack = os.path.join(GAME, 'packfiles', 'pc', 'cache', 'interface.vpp_pc')
    names = ('vint_doc_containers.asm_pc', 'cell_playlist.str2_pc', 'cell_music_menu.str2_pc')
    return {n: d for n, d in vpp_tool.read_pack(pack)[1] if n in names}


def lua_entry(str2, name):
    """where the size of a file is in the directory of a .str2_pc"""
    count, directory = struct.unpack_from('<I', str2, 0x154)[0], struct.unpack_from('<I', str2, 0x15C)[0]
    at = (0x800 + directory + 0x7FF) & ~0x7FF
    for i in range(count):
        n = at + struct.unpack_from('<I', str2, 0x800 + i * 24)[0]
        if str2[n:str2.index(b'\0', n)] == name:
            return 0x800 + i * 24 + 12


def grown(str2, name, by):
    """the package with another size for one file (only its directory is ever read here)"""
    at = lua_entry(str2, name)
    return str2[:at] + struct.pack('<I', struct.unpack_from('<I', str2, at)[0] + by) + str2[at + 4:]


def resized(asm, container, str2, lua, by):
    """the .asm_pc with the size of that file changed in one container"""
    size = struct.unpack_from('<I', str2, lua_entry(str2, lua))[0]
    start = asm.index(container)
    end = asm.index(b'.vint_doc', asm.index(lua, start) + len(lua) + 200)
    assert asm[start:end].count(struct.pack('<I', size)) == 2
    return asm[:start] + asm[start:end].replace(struct.pack('<I', size), struct.pack('<I', size + by)) + asm[end:]


def loose_files(loose_package):
    """loose_package 'stale': both menus lie loose in the game folder, but the sizes in the loose .asm_pc are the game's.
    Otherwise: a mod makes the Mixtape menu bigger; an older mod has put its own sizes for the station menu (and with
    loose_package its own Mixtape menu) right into the game folder"""
    def make(mods):
        g, folder = game_interface(), os.path.dirname(mods)
        asm, package = g['vint_doc_containers.asm_pc'], g['cell_playlist.str2_pc']
        vpp_tool.write_pack(os.path.join(mods, 'a_menu.vpp_pc'), [('cell_playlist.str2_pc', grown(package, b'cell_playlist.lua', 100))])
        if loose_package == 'stale':
            with open(os.path.join(folder, 'cell_music_menu.str2_pc'), 'wb') as f:
                f.write(grown(g['cell_music_menu.str2_pc'], b'cell_music_menu.lua', 3))
        else:
            asm = resized(asm, MUSIC_MENU, g['cell_music_menu.str2_pc'], b'cell_music_menu.lua', 3)
        if loose_package == 'stale':
            with open(os.path.join(folder, 'cell_playlist.str2_pc'), 'wb') as f:
                f.write(grown(package, b'cell_playlist.lua', 7))
        elif loose_package:
            asm = resized(asm, PLAYLIST, package, b'cell_playlist.lua', 7)
            with open(os.path.join(folder, 'cell_playlist.str2_pc'), 'wb') as f:
                f.write(grown(package, b'cell_playlist.lua', 7))
        with open(os.path.join(folder, 'vint_doc_containers.asm_pc'), 'wb') as f:
            f.write(asm)
    return make


def with_loose(check, loose_package):
    def both(info, game):
        bad, name = check(info, game), 'vint_doc_containers.asm_pc'
        g = game_interface()
        merged = dict(vpp_tool.read_pack(info['merged'])[1]).get(name) if info['merged'] else None
        # both changed the same file in it at the same place: the loose one stays in use
        used = "nothing to merge, the loose cell_playlist.str2_pc's copy used as is" in info['log']
        if used != bool(loose_package):
            bad.append('line about the loose package: %s' % used)
        if loose_package is True:   # the sizes in the loose file are right for the loose package: nothing to change
            if merged is not None or info['now'].get('disk_hook'):
                bad.append('the loose asm was replaced though it is right')
            return bad
        want = resized(resized(g[name], MUSIC_MENU, g['cell_music_menu.str2_pc'], b'cell_music_menu.lua', 3),
                       PLAYLIST, g['cell_playlist.str2_pc'], b'cell_playlist.lua', 7 if loose_package else 100)
        if merged != want:
            bad.append('merged asm: %s' % ('missing' if merged is None else 'not the loose one with the new sizes of the mod'))
        if not info['now'].get('disk_hook') or 'which the game reads instead' not in info['log']:
            bad.append('the game would still read the loose asm')
        return bad
    return both


def unpacked(str2):
    count, directory = struct.unpack_from('<I', str2, 0x154)[0], struct.unpack_from('<I', str2, 0x15C)[0]
    names = (0x800 + directory + 0x7FF) & ~0x7FF
    data = (names + struct.unpack_from('<I', str2, 0x160)[0] + 0x7FF) & ~0x7FF
    whole, out, at = zlib.decompressobj().decompress(str2[data:]), [], 0
    for i in range(count):
        n, _, _, size = struct.unpack_from('<4I', str2, 0x800 + i * 24)
        out.append((str2[names + n:str2.index(b'\0', names + n)].decode(), whole[at:at + size]))
        at += size
    return out


def packed_again(str2, files):
    """the same package with other contents: one zlib stream, flushed after each file"""
    count, directory = len(files), struct.unpack_from('<I', str2, 0x15C)[0]
    names = (0x800 + directory + 0x7FF) & ~0x7FF
    data = (names + struct.unpack_from('<I', str2, 0x160)[0] + 0x7FF) & ~0x7FF
    head, z, body, at = bytearray(str2[:data]), zlib.compressobj(9), b'', 0
    for i, (_, d) in enumerate(files):
        piece = z.compress(d) + z.flush(zlib.Z_SYNC_FLUSH)
        struct.pack_into('<3I', head, 0x800 + i * 24 + 8, at, len(d), len(piece))
        body, at = body + piece, at + len(d)
    struct.pack_into('<I', head, 0x164, at)
    struct.pack_into('<I', head, 0x168, len(body))
    struct.pack_into('<I', head, 0x158, data + len(body))
    return bytes(head) + body


def loose_and_mod(mods):
    """a loose menu script with a line at the start, a mod's with one at the end"""
    package = game_interface()['cell_music_menu.str2_pc']
    def changed(change):
        return packed_again(package, [(n, change(d) if n == 'cell_music_menu.lua' else d) for n, d in unpacked(package)])
    vpp_tool.write_pack(os.path.join(mods, 'a_menu.vpp_pc'), [('cell_music_menu.str2_pc', changed(lambda d: d + b'\r\n-- from the mod\r\n'))])
    with open(os.path.join(os.path.dirname(mods), 'cell_music_menu.str2_pc'), 'wb') as f:
        f.write(changed(lambda d: b'-- loose\r\n' + d))


def with_both(check):
    def both(info, game):
        bad = check(info, game)
        merged = dict(vpp_tool.read_pack(info['merged'])[1]) if info['merged'] else {}
        lua = dict(unpacked(merged['cell_music_menu.str2_pc']))['cell_music_menu.lua'] if 'cell_music_menu.str2_pc' in merged else b''
        if not lua.startswith(b'-- loose') or b'-- from the mod' not in lua:
            bad.append('the loose menu and the mod\'s are not merged')
        if 'vint_doc_containers.asm_pc' not in merged:
            bad.append('no sizes for the merged menu')
        if not info['now'].get('disk_hook') or 'the loose cell_music_menu.str2_pc is in the merged copy' not in info['log']:
            bad.append('the game would still read the loose menu')
        return bad
    return both


def with_crusher(check):
    def both(info, game):
        bad = check(info, game)
        log = open(os.path.join(info['dir'], 'LimitAdjuster.log'), errors='replace').read()
        if '1 vehicle(s) crush cars like tanks (Chassis_Can_Crush): test_truck' not in log:
            bad.append('the crushing car did not reach the adjuster')
        return bad
    return both


def with_files(check, sims):
    def both(info, game):
        bad, out = check(info, game), open(os.path.join(info['dir'], 'boot_files.txt')).read()
        if not re.fullmatch(r'record \d+ size 512 mark A\nagain same\nsim mark A\n', out):
            bad.append('files: ' + out.strip())
        log = open(os.path.join(info['dir'], 'PackfileLoader.log'), errors='replace').read()
        if log.count('mod anims: 1 loaded, 1 already loaded, 1 without an anim_files entry, 1 failed') != 1:
            bad.append('animation count missing or wrong in the log')
        if log.count(sims) != 1:
            bad.append('cloth physics count missing or wrong in the log')
        return bad
    return both


def many_files(mods):
    """six packs of 600 files: about 30 KB of names and directory each, so three fit; a tiny one after them still does"""
    for p in 'abcdef':
        vpp_tool.write_pack(os.path.join(mods, f'{p}_many.vpp_pc'), [(f'{p}_some_mod_file_name_{i:04}.dat', b'x') for i in range(600)])
    vpp_tool.write_pack(os.path.join(mods, 'g_tiny.vpp_pc'), [('tiny.dat', b'x')])


def many_tables(mods):
    """every table is merged, so the merged packfile lists all of them again: one pack fits, not three"""
    for p in 'abc':
        vpp_tool.write_pack(os.path.join(mods, f'{p}_tables.vpp_pc'), [(f'{p}_some_mod_table_name_{i:04}.xtbl', table(1)) for i in range(550)])


def count_mods(n):
    """n small packfiles, every one with its own file and all with one table to merge"""
    def make(mods):
        for i in range(n):
            vpp_tool.write_pack(os.path.join(mods, 'm%04d.vpp_pc' % i),
                                [('only_%04d.txt' % i, b'x'), ('count_test.xtbl', table(1, 'Mod').replace(b'row_0', b'mod_%04d' % i))])
    return make


def most_mods(check, found, skipped):
    """the loader's maximum: that many mods are taken, the rest is skipped by name, and all tables are merged"""
    def both(info, game):
        bad, log = check(info, game), info['log']
        if len(info['found']) != found:
            bad.append('%d mods taken, expected %d' % (len(info['found']), found))
        out = re.findall(r'^  SKIPPED (\S+): more than', log, re.M)
        if out != skipped:
            bad.append('skipped: %s' % out)
        rows = dict(vpp_tool.read_pack(info['merged'])[1]).get('count_test.xtbl', b'').count(b'mod_') if info['merged'] else 0
        if rows != found:
            bad.append('%d of %d merged entries' % (rows, found))
        return bad
    return both


def texts_and_full(mods):
    """the second pack fills the pool to the last bytes, so the merged text files of the first have no room: only the
    merge shows it, and the choice is made again"""
    vpp_tool.write_pack(os.path.join(mods, 'a_text.vpp_pc'), [('a.strings.txt', b'A_NEW_TEXT = Hello\n')])
    use = sum(sum(struct.unpack_from('<2I', open(p, 'rb').read(0x170), 0x15C)) + 0x20 for p in game_packs(GAME))
    free = VANILLA['pool'] - use - 0x10 - 0x20                          # as the loader counts; - the second round's reserve
    free -= pool_bytes(os.path.join(mods, 'a_text.vpp_pc')) + 0x20 + 0x20 + 60
    vpp_tool.write_pack(os.path.join(mods, 'b_full.vpp_pc'), [(f'some_file_{i:04}.dat', b'x') for i in range(free // (24 + 19))])


def big_textures(mods):
    vpp_tool.write_pack(os.path.join(mods, 'a_big.vpp_pc'), [('ui_bms_big.cpeg_pc', b'x' * 64), ('ui_bms_big.gpeg_pc', b'x' * 0x100000),
                                                            ('big_only.xtbl', table(2))])
    vpp_tool.write_pack(os.path.join(mods, 'b_small.vpp_pc'), [('ui_bms_small.cpeg_pc', b'x' * 64), ('ui_bms_small.gpeg_pc', b'x' * 0x20000)])
    vpp_tool.write_pack(os.path.join(mods, 'c_over.vpp_pc'), [('ui_bms_over.cpeg_pc', b'x' * 64), ('ui_bms_over.gpeg_pc', b'x' * 0x40000)])


def junction(link, target):
    subprocess.check_call(['cmd', '/c', 'mklink', '/J', link, target], stdout=subprocess.DEVNULL)



def packed(mods):
    """a condensed pack, and a compressed one with files the game reads whole, files it can't read, and a tiny bank"""
    plain = os.path.join(mods, 'a_condensed.vpp_pc')
    vpp_tool.write_pack(plain, [('whole.txt', b'x' * 100)])
    with open(plain, 'r+b') as f:
        f.seek(0x14C)
        f.write(struct.pack('<I', 2))
    path = os.path.join(mods, 'b_compressed.vpp_pc')
    inner = [('some_text.txt', b'x' * 5000), ('srtt_test_new.str2_pc', b'x' * 5000), ('srtt_test_media.mbnk_pc', b'x' * 5000),
             ('srtt_test_tiny.mbnk_pc', b'x' * 100)]
    vpp_tool.write_pack(path, [(n, zlib.compress(d)) for n, d in inner])
    with open(path, 'r+b') as f:
        f.seek(0x14C)
        f.write(struct.pack('<I', 1))
        for i, (_, d) in enumerate(inner):
            f.seek(0x800 + i * 24 + 12)
            f.write(struct.pack('<2I', len(d), len(zlib.compress(d))))
    vpp_tool.write_pack(os.path.join(mods, 'c_plain.vpp_pc'), [('srtt_test_plain.mbnk_pc', b'x' * 5000)])


def with_warnings(check):
    def both(info, game):
        bad = check(info, game)
        found = re.findall(r'^  WARNING: (\S+) is a (\w+) packfile', info['log'], re.M)
        if found != [('a_condensed.vpp_pc', 'condensed'), ('b_compressed.vpp_pc', 'compressed')]:
            bad.append('warnings about packed mods: %s' % found)
        if not re.search(r"these 2 of its files.*\n    srtt_test_media\.mbnk_pc\n    srtt_test_new\.str2_pc\n(?!    )", info['log']):
            bad.append('the files the game can\'t read are not listed')
        return bad
    return both


DLC_TABLE = 'dlc1_character_definitions.xtbl'     # in patch_compressed and in dlc1


def two_patches(mods):
    """a mod changes one menu; the game folder's two patch packfiles have different sizes for another one"""
    package = game_interface()['cell_music_menu.str2_pc']
    vpp_tool.write_pack(os.path.join(mods, 'a_menu.vpp_pc'), [('cell_music_menu.str2_pc', grown(package, b'cell_music_menu.lua', 3)),
        (DLC_TABLE, b'<root><Table><Character_Definition><Name>from_the_mod</Name></Character_Definition></Table></root>')])


def own_patches(cache):
    """a small game folder: two packfiles of the game, and the two patch packfiles and dlc1 made here"""
    g = game_interface()
    asm, package = g['vint_doc_containers.asm_pc'], g['cell_playlist.str2_pc']
    for f in ('interface.vpp_pc', 'misc_tables.vpp_pc'):
        shutil.copyfile(os.path.join(GAME, 'packfiles', 'pc', 'cache', f), os.path.join(cache, f))
    vpp_tool.write_pack(os.path.join(cache, 'dlc1.vpp_pc'), [
        (DLC_TABLE, b'<root><Table><Character_Definition><Name>from_the_dlc</Name></Character_Definition></Table></root>')])
    for name, by in (('patch_uncompressed.vpp_pc', 100), ('patch_compressed.vpp_pc', 7)):
        vpp_tool.write_pack(os.path.join(cache, name), [('vint_doc_containers.asm_pc', resized(asm, PLAYLIST, package, b'cell_playlist.lua', by)),
                                                        ('cell_playlist.str2_pc', grown(package, b'cell_playlist.lua', by))]
                            + ([(DLC_TABLE, b'<root><Table><Character_Definition><Name>from_the_patch</Name></Character_Definition></Table></root>')]
                               if by == 7 else []))


def with_first_patch(check):
    """patch_uncompressed is the one the game searches first, so its sizes must be kept"""
    def both(info, game):
        bad, name = check(info, game), 'vint_doc_containers.asm_pc'
        g = game_interface()
        merged = dict(vpp_tool.read_pack(info['merged'])[1]).get(name) if info['merged'] else None
        if merged != resized(resized(g[name], MUSIC_MENU, g['cell_music_menu.str2_pc'], b'cell_music_menu.lua', 3),
                             PLAYLIST, g['cell_playlist.str2_pc'], b'cell_playlist.lua', 100):
            bad.append('merged asm: %s' % ('missing' if merged is None else 'not based on patch_uncompressed'))
        table = dict(vpp_tool.read_pack(info['merged'])[1]).get(DLC_TABLE, b'') if info['merged'] else b''
        if table.count(b'<Name>') != 2 or b'from_the_patch' not in table or b'from_the_mod' not in table:
            bad.append('%s is not based on patch_compressed' % DLC_TABLE)
        return bad
    return both


BIG_CHARACTERS = {b'npc_killbane_spacesuit': 0x300000, b'luchador_male_clifford_high': 7500000}     # what they get on top


def with_more_gpu(asm, container, more):
    """the .asm_pc with a bigger first file in one container -> it, and what the container then needs"""
    at = asm.index(struct.pack('<H', len(container)) + container) + 2 + len(container)
    count = struct.unpack_from('<H', asm, at + 3)[0]
    at += 9
    at += 2 + struct.unpack_from('<H', asm, at)[0]                      # name of its packfile
    at += 4 + struct.unpack_from('<I', asm, at)[0] + 4                  # extra data, bytes to read
    out, need, sizes = bytearray(asm), more + 0x80 * count, at
    at += 8 * count
    for i in range(count):
        at += 2 + struct.unpack_from('<H', asm, at)[0] + 4
        gpu = struct.unpack_from('<I', asm, at + 4)[0]
        need += gpu
        if i == 0:
            struct.pack_into('<I', out, at + 4, gpu + more)
            struct.pack_into('<I', out, sizes + 4, struct.unpack_from('<I', asm, sizes + 4)[0] + more)
        at += 9
    return bytes(out), need


def changed_characters():
    pack = os.path.join(GAME, 'packfiles', 'pc', 'cache', 'characters.vpp_pc')
    asm, needs = dict(vpp_tool.read_pack(pack)[1])['character_containers.asm_pc'], []
    for name, more in BIG_CHARACTERS.items():
        asm, need = with_more_gpu(asm, name, more)
        needs.append(need)
    return asm, needs


def big_characters(mods):
    """a character and a close-up with much bigger textures (only their sizes are ever read here)"""
    vpp_tool.write_pack(os.path.join(mods, 'a_characters.vpp_pc'), [('character_containers.asm_pc', changed_characters()[0])])


def with_characters(check, adjuster):
    def both(info, game):
        bad = check(info, game)
        log = open(os.path.join(info['dir'], 'LimitAdjuster.log'), errors='replace').read() if adjuster else ''
        for name, need, room in zip(('character slot', 'character close-up'), changed_characters()[1], (0x200000, 0x280000)):
            if '  content needs: %s %d\n' % (name, need) not in info['log'] and 'nothing has changed since' not in info['log']:
                bad.append('%s: %d not counted' % (name, need))
            if not adjuster:
                if 'WARNING: %s: %d needed, the game has room for %d' % (name, need, room) not in info['log']:
                    bad.append('%s: no warning without the adjuster' % name)
                continue
            m = re.search(r'auto: %s needs %d -> capacity %d -> (\d+)' % (name, need, room), log)
            if not m or int(m[1]) < need:
                bad.append('%s: the adjuster did not make the room' % name)
        return bad
    return both


def in_folders(check, *plugin_dirs):
    """the plugins run from scripts / plugins: everything the loader writes still goes to the game folder"""
    def both(info, game):
        bad = check(info, game)
        for d in filter(None, plugin_dirs):
            extra = [f for f in os.listdir(os.path.join(info['dir'], d)) if not f.startswith('LimitAdjuster.') and f != 'PackfileLoader.asi']
            if extra:
                bad.append(f'unexpected files in {d}: {extra}')
        return bad
    return both


def run(game, scratch, name, mods, adjuster, check, loader_dir='', adjuster_dir=''):
    d = os.path.abspath(os.path.join(scratch, 'boot_' + name))
    links = [os.path.join(d, n) for n in ('packfiles', 'mods')]
    if os.path.exists(d):
        for l in links:
            if os.path.isjunction(l):
                os.rmdir(l)                      # the junction only
        shutil.rmtree(d)
    os.makedirs(d)
    for p in filter(None, {loader_dir, adjuster_dir}):
        os.makedirs(os.path.join(d, p))
    if mods is two_patches:
        cache = os.path.join(d, 'packfiles', 'pc', 'cache')
        os.makedirs(cache)
        own_patches(cache)
    else:
        junction(links[0], os.path.join(game, 'packfiles'))
    if isinstance(mods, str):
        junction(links[1], os.path.abspath(mods))
    else:
        os.makedirs(links[1])
        mods(links[1])
    shutil.copyfile(os.path.join(BUILD, 'PackfileLoader.asi'), os.path.join(d, loader_dir, 'PackfileLoader.asi'))
    if adjuster:
        shutil.copyfile(adjuster, os.path.join(d, adjuster_dir, 'LimitAdjuster.asi'))
    plugins = [os.path.join(loader_dir, 'PackfileLoader.asi')]
    if mods is files:
        shutil.copyfile(os.path.join(BUILD, 'boot_files.dll'), os.path.join(d, 'boot_files.dll'))
        plugins.append('boot_files.dll')
    try:
        r = subprocess.run([os.path.join(BUILD, 'selftest.exe'), 'boot-check', game, d] + plugins, capture_output=True, text=True)
        log = open(os.path.join(d, 'PackfileLoader.log'), errors='replace').read()
        now = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', r.stdout)}
        bad = [] if r.returncode == 0 else ['exit code %d: %s' % (r.returncode, r.stdout)]
        found = re.findall(r'^  found (\S+) ', log, re.M)
        # the choice of the last round counts: a pack is out if it was named after the last "chosen and merged again"
        left_out = list(dict.fromkeys(re.findall(r'^  LEFT OUT (\S+): ', log[log.rfind('chosen and merged again') + 1:], re.M)))
        merged = os.path.join(d, 'mods_cache', 'patch_mods.vpp_pc')
        info = dict(log=log, now=now, found=found, out=left_out, mounted=[f for f in found if f not in left_out],
                    merged=merged if 'merged table(s) to' in log else None, dir=d)
        if not now.get('mount_hook') or not now.get('soundboot_hook'):
            bad.append('hooks missing')
        bad += check(info, game)
        # the second start: nothing has changed, so the merge isn't done again, and the game must end up the same
        first_log, first_out = log, r.stdout
        r = subprocess.run([os.path.join(BUILD, 'selftest.exe'), 'boot-check', game, d] + plugins, capture_output=True, text=True)
        log = open(os.path.join(d, 'PackfileLoader.log'), errors='replace').read()
        if found and 'nothing has changed since' not in log:
            bad.append('second start: merged again')
        if r.stdout != first_out:
            bad.append('second start: other limits or hooks: %s / %s' % (first_out.strip(), r.stdout.strip()))
        again = dict(info, log=log, now={k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', r.stdout)})
        bad += ['second start: ' + x for x in check(again, game)]
        calls = [[l for l in t.splitlines() if '-> adjuster capacity' in l or 'interface' in l] for t in (first_log, log)]
        if calls[0] != calls[1]:
            bad.append('second start: other numbers for the adjuster')
        return name, bad, '%d mods found, %d left out, packfile count %s%s' % (
            len(found), len(left_out), now.get('packs'), ', merged again' if 'merged again' in log else '')
    finally:
        for l in links:
            if os.path.isjunction(l):
                os.rmdir(l)


def with_adjuster(info, game):
    now, bad = info['now'], []
    n = len(info['found']) + bool(info['merged'])
    if now['packs'] != VANILLA['packs'] + n:
        bad.append('packfile count %d for %d packfiles: raised twice or not at all' % (now['packs'], n))
    if now['files'] <= VANILLA['files'] or now['pool'] <= VANILLA['pool'] or info['out'] or 'NOT FOUND' in info['log']:
        bad.append('the adjuster did not make the room: %s' % now)
    return bad


def alone(expect_out=None, again=False):
    def check(info, game):
        now, log, bad = info['now'], info['log'], []
        n = len(info['mounted']) + bool(info['merged'])
        if now['packs'] != VANILLA['packs'] + n:
            bad.append('packfile count %d for %d packfiles' % (now['packs'], n))
        for k in ('files', 'pool', 'gpu', 'gpu2'):
            if now[k] != VANILLA[k]:
                bad.append('%s changed to %d' % (k, now[k]))
        if 'LIMIT ADJUSTER NOT FOUND' not in log:
            bad.append('no line about the missing adjuster')
        if len(info['found']) < 5 and ('(.sim_pc)' in log or '(.anim_pc)' in log):
            bad.append('a warning about a few physics files or animations, which load without the adjuster')
        if expect_out is not None and info['out'] != expect_out:
            bad.append('left out: %s, expected %s' % (info['out'], expect_out))
        if again != ('merged again' in log):
            bad.append('second round: %s' % (not again))
        # own count of the pool: the game's packs, the mods and the merged pack must fit
        use = sum(map(pool_bytes, game_packs(game)))
        for m in info['mounted']:
            p = os.path.join(info['dir'], 'mods', m)
            use += pool_bytes(p if os.path.isfile(p) else os.path.join(info['dir'], 'mods_cache', m))
        if info['merged']:
            use += pool_bytes(info['merged'])
        if use + 0x10 > VANILLA['pool']:
            bad.append('packfile pool over: %d of %d' % (use, VANILLA['pool']))
        # nothing of a pack that was left out may be in the merged packfile
        if info['merged'] and 'a_big.vpp_pc' in info['out'] and any(n == 'big_only.xtbl' for n, _ in vpp_tool.read_pack(info['merged'])[1]):
            bad.append('the merged packfile has files of a pack that was left out')
        return bad
    return check


def main():
    if not 4 <= len(sys.argv) <= 6:
        raise SystemExit(__doc__)
    global GAME
    GAME = game = os.path.abspath(sys.argv[1])
    scratch, adjuster = (os.path.abspath(p) for p in sys.argv[2:4])
    jobs = [('adjuster_characters', big_characters, adjuster, with_characters(with_adjuster, True)),
            ('alone_characters', big_characters, None, with_characters(alone([]), False)),
            ('adjuster_two_patches', two_patches, adjuster, with_first_patch(with_adjuster)),
            ('adjuster_small', small_mods, adjuster, with_adjuster),
            ('adjuster_many', many_files, adjuster, with_adjuster),
            ('alone_small', small_mods, None, alone([])),
            ('alone_many', many_files, None, alone(['d_many.vpp_pc', 'e_many.vpp_pc', 'f_many.vpp_pc'])),
            ('alone_tables', many_tables, None, alone(['b_tables.vpp_pc', 'c_tables.vpp_pc'])),
            ('alone_again', texts_and_full, None, alone(['b_full.vpp_pc'], again=True)),
            ('adjuster_512', count_mods(512), adjuster, most_mods(with_adjuster, 512, [])),
            ('alone_514', count_mods(514), None, most_mods(alone([]), 512, ['m0512.vpp_pc', 'm0513.vpp_pc'])),
            ('adjuster_files', files, adjuster, with_files(with_adjuster, 'mod sims: 3 registered, 1 already existing, 1 failed, 0 without room')),
            ('alone_files', files, None, with_files(alone([]), 'mod sims: 2 registered, 1 already existing, 1 failed, 1 without room; registry 384/384')),
            ('adjuster_crush', crushing_car, adjuster, with_crusher(with_adjuster)),
            ('adjuster_loose', loose_files(False), adjuster, with_loose(with_adjuster, False)),
            ('alone_loose', loose_files(False), None, with_loose(alone([]), False)),
            ('adjuster_loose_menu', loose_files(True), adjuster, with_loose(with_adjuster, True)),
            ('adjuster_loose_stale', loose_files('stale'), adjuster, with_loose(with_adjuster, 'stale')),
            ('adjuster_loose_and_mod', loose_and_mod, adjuster, with_both(with_adjuster)),
            ('adjuster_packed', packed, adjuster, with_warnings(with_adjuster)),
            ('alone_packed', packed, None, with_warnings(alone([]))),
            ('alone_textures', big_textures, None, alone(['a_big.vpp_pc', 'c_over.vpp_pc'])),
            ('scripts_both', small_mods, adjuster, in_folders(with_adjuster, 'scripts'), 'scripts', 'scripts'),
            ('scripts_loader', small_mods, adjuster, in_folders(with_adjuster, 'scripts'), 'scripts', ''),
            ('scripts_adjuster', small_mods, adjuster, in_folders(with_adjuster, 'scripts'), '', 'scripts'),
            ('plugins_both', small_mods, adjuster, in_folders(with_adjuster, 'plugins'), 'plugins', 'plugins'),
            ('scripts_alone', small_mods, None, in_folders(alone([]), 'scripts'), 'scripts', '')]
    if len(sys.argv) > 4:
        jobs = [('alone_real', sys.argv[4], None, alone()), ('adjuster_real', sys.argv[4], adjuster, with_adjuster)] + jobs
    if os.environ.get('ONLY'):              # some of them: ONLY=loose
        jobs = [j for j in jobs if os.environ['ONLY'] in j[0]]
    if len(sys.argv) > 5:
        jobs.append(('old_adjuster', small_mods, os.path.abspath(sys.argv[5]), alone([])))
    with ThreadPoolExecutor(4) as ex:
        results = list(ex.map(lambda j: run(game, scratch, *j), jobs))
    for name, bad, text in results:
        print(f'{"FAILED" if bad else "ok    "} {name}: {text}')
        for b in bad:
            print('       ', b)
    return int(any(bad for _, bad, _ in results))


if __name__ == '__main__':
    sys.exit(main())
