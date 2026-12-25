"""Packs every example_* folder here into <folder name>.vpp_pc next to it.

    python build_examples.py

Copy the packfiles you want to try into <game>\\mods\\ (with the game closed).
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), 'tools'))
from vpp_tool import write_pack  # noqa: E402

for name in sorted(os.listdir(HERE)):
    folder = os.path.join(HERE, name)
    if not (name.startswith('example_') and os.path.isdir(folder)):
        continue
    files = [(f, open(os.path.join(folder, f), 'rb').read()) for f in sorted(os.listdir(folder))]
    write_pack(os.path.join(HERE, name + '.vpp_pc'), files)
    print(f'{name}.vpp_pc  <-  {", ".join(f for f, _ in files)}')
