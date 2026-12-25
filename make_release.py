"""Builds the loader and assembles the release:

    python make_release.py             # build + assemble
    python make_release.py --no-build  # reuse build\\PackfileLoader.asi

Output: dist\\SRTT-PackfileLoader_v<version>\\ and dist\\SRTT-PackfileLoader_v<version>.zip
(version from LOADER_VERSION in src\\srtt_packfile_loader.cpp).
"""
import os
import re
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.abspath(__file__))


def version():
    src = open(os.path.join(ROOT, 'src', 'srtt_packfile_loader.cpp'), encoding='utf-8').read()
    return re.search(r'#define LOADER_VERSION "([^"]+)"', src).group(1)


def main():
    ver = version()
    asi = os.path.join(ROOT, 'build', 'PackfileLoader.asi')
    if '--no-build' not in sys.argv:
        subprocess.check_call(['cmd', '/c', os.path.join(ROOT, 'build.bat')], cwd=ROOT)
    if not os.path.exists(asi):
        raise SystemExit('build\\PackfileLoader.asi missing -- run build.bat')
    subprocess.check_call([sys.executable, os.path.join(ROOT, 'examples', 'build_examples.py')])

    name = f'SRTT-PackfileLoader_v{ver}'
    out = os.path.join(ROOT, 'dist', name)
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, 'game_folder', 'mods'))
    os.makedirs(os.path.join(out, 'tools'))

    def put(src, dst):
        os.makedirs(os.path.dirname(os.path.join(out, dst)), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, src), os.path.join(out, dst))

    for f in ['README.md', 'MODDING.md', 'CHANGELOG.md', 'THIRD_PARTY_LICENSES.md']:
        put(f, f)
    put('LICENSE', 'LICENSE.txt')
    put(asi, os.path.join('game_folder', 'PackfileLoader.asi'))
    with open(os.path.join(out, 'game_folder', 'mods', 'PUT_MOD_PACKFILES_HERE.txt'), 'w') as f:
        f.write('Put mod packfiles (*.vpp_pc) in this folder. Delete a file to uninstall that mod.\n')
    put(os.path.join('tools', 'vpp_tool.py'), os.path.join('tools', 'vpp_tool.py'))
    ex = os.path.join(ROOT, 'examples')
    for item in sorted(os.listdir(ex)):
        p = os.path.join(ex, item)
        if os.path.isdir(p) and item.startswith('example_'):
            for f in sorted(os.listdir(p)):
                put(os.path.join(p, f), os.path.join('examples', item, f))
        elif item in ('README.md', 'build_examples.py') or item.endswith('.vpp_pc'):
            put(p, os.path.join('examples', item))

    zpath = out + '.zip'
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        for root, dirs, files in os.walk(out):
            dirs.sort()
            for f in sorted(files):
                full = os.path.join(root, f)
                z.write(full, os.path.join(name, os.path.relpath(full, out)))
    print(f'release: {out}\nzip:     {zpath} ({os.path.getsize(zpath) // 1024} KB)')


if __name__ == '__main__':
    main()
