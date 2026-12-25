r"""Offline checks of mods\load_order.txt.

    python tests/load_order_tests.py <loader.dll> <bin dir> <copy of the game folder> <work dir>

Arguments as for strings_tests.py. Several mods change the same text and the first one must win; the packfiles must be
mounted in the same order, and a merge after a change must give the same files and log as one from nothing.
"""
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import strings_tests as t  # noqa: E402

ORDER = os.path.join(t.MODS, 'load_order.txt')
TEXT = t.parse(t.FILES['static_us.le_strings'])[0][0]


def order(text, encoding='ascii'):
    with open(ORDER, 'wb') as f:
        f.write(text.encode(encoding))


def scenarios(alone):
    shutil.rmtree(t.MODS, ignore_errors=True)
    shutil.rmtree(os.path.join(t.WORK, 'inc'), ignore_errors=True)
    os.makedirs(t.MODS)

    def c(name, want, log=(), no_log=('WARNING', 'NOTE'), hit=None):
        text = t.check(name, {'us': {TEXT: want.split()[0]}} if want else {}, alone=alone, hit=hit)
        bad = []
        got = [os.path.basename(m)[:-7] for m in re.findall(r'^  (.*?\.vpp_pc) \(\d+ files, \d+ bytes of names\)$', text.split('to mount')[1], re.M)]
        if got != want.split():
            bad.append(f'order: {got}')
        bad += [f'no log line: {x}' for x in log if x not in text] + [f'log line: {x}' for x in no_log if x in text]
        if bad:
            print('FAILED', name, *bad, sep='\n        ')
            t.failures.append(name)

    for m in ('alpha', 'Bravo', 'charlie', 'delta\u00e9'):
        t.put(m, ('static_us.le_strings', t.build({TEXT: m})))
    os.makedirs(os.path.join(t.MODS, 'echo'))
    with open(os.path.join(t.MODS, 'echo', 'static_us.le_strings'), 'wb') as f:
        f.write(t.build({TEXT: 'echo'}))

    # the log is in the system's code page
    D = 'delta\u00e9'
    c('no list', f'alpha Bravo charlie {D} echo', no_log=['load order:'])
    order('charlie\n')
    c('one first', f'charlie alpha Bravo {D} echo', ['load order: from mods\\load_order.txt', 'mods\\load_order.txt'])
    c('nothing changed', f'charlie alpha Bravo {D} echo', hit=True)
    order('; my mods\r\n\r\n  charlie\t; the best one\r\n')
    c('only comments changed', f'charlie alpha Bravo {D} echo', hit=True)
    order('ECHO\nbravo.VPP_PC\n')
    c('folder, other case, with extension', f'echo Bravo alpha charlie {D}', hit=False)
    order('*\nalpha')
    c('last', f'Bravo charlie {D} echo alpha', hit=False)
    order('echo\\\n*\ncharlie\nalpha\n')
    c('first and last', f'echo Bravo {D} charlie alpha')
    order(f'\ufeff{D}\n*', 'utf-8')
    c('UTF-8 with a mark', f'{D} alpha Bravo charlie echo')
    order(D, 'utf-8')
    c('UTF-8', f'{D} alpha Bravo charlie echo', hit=False)
    order(f'\ufeffcharlie\r\n{D}\r\n', 'utf-16le')
    c('UTF-16', f'charlie {D} alpha Bravo echo')
    order(D, 'cp1252')
    c('system code page', f'{D} alpha Bravo charlie echo')
    order('nothere\necho\n*\nEcho.vpp_pc\n*\nasm\nstrings\n')
    c('names that do not fit', f'echo alpha Bravo charlie {D}',
      ['WARNING: load_order.txt: there is no mod called nothere', 'WARNING: load_order.txt has Echo.vpp_pc twice', 'WARNING: load_order.txt has * twice',
       'NOTE: load_order.txt: the folder asm always', 'NOTE: load_order.txt: the folder strings always'], ())
    order('; nothing in it\n')
    c('only a comment', f'alpha Bravo charlie {D} echo', no_log=['load order:'], hit=False)
    order('')
    c('empty', f'alpha Bravo charlie {D} echo', no_log=['load order:', 'WARNING'], hit=True)
    order('echo')
    t.put('echo', ('static_us.le_strings', t.build({TEXT: 'packed'})))
    c('folder and packfile with one name', f'echo alpha Bravo charlie {D}', ['SKIPPED echo.vpp_pc'], ['WARNING'])
    os.remove(os.path.join(t.MODS, 'echo.vpp_pc'))
    t.drop('echo')
    c('listed mod removed', f'alpha Bravo charlie {D}', ['there is no mod called echo'], ())
    os.remove(ORDER)
    c('list removed', f'alpha Bravo charlie {D}', no_log=['load order:', 'WARNING'])
    t.drop('alpha', 'Bravo', 'charlie', D)
    t.put('zz_other', ('zz.txt', 'x'))      # marks the folder as the tests' own


def main():
    if os.path.isdir(t.MODS) and os.listdir(t.MODS) and not os.path.exists(os.path.join(t.MODS, 'zz_other.vpp_pc')):
        raise SystemExit('the mods folder of the copy must be empty: ' + t.MODS)
    os.makedirs(t.WORK, exist_ok=True)
    scenarios(False)
    scenarios(True)
    print('FAILED: ' + ', '.join(t.failures) if t.failures else 'all ok')
    return bool(t.failures)


if __name__ == '__main__':
    sys.exit(main())
