#!/usr/bin/env python3
"""Build sdprep/index.html from app.html.

    python3 sdprep/build.py oxygen.gba "beta 1"

Fills in app.html's placeholders: the cheat pack index (data/index.json), the English cheat
files (data/translated.json), the cart shell picture (data/shell.json), and the Oxygen program
(oxygen.gba, as base64) with its version, which the Card tab's kernel maker links with the
person's official kernel. Rebuild the page for every Oxygen release.
"""
import base64, os, sys
if len(sys.argv) != 3:
    sys.exit(__doc__)
oxy, ver = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
s = open(os.path.join(here, 'app.html'), encoding='utf-8').read()
for key, name in (('__INDEX__', 'index.json'), ('__TR__', 'translated.json'), ('__SHELL__', 'shell.json')):
    data = open(os.path.join(here, 'data', name), encoding='utf-8').read().strip()
    s = s.replace(key, data.replace('</', '<\\/'))
s = s.replace('__OXYGEN__', base64.b64encode(open(oxy, 'rb').read()).decode()).replace('__OXYVER__', ver)
open(os.path.join(here, 'index.html'), 'w', encoding='utf-8').write(s)
print('sdprep/index.html:', len(s), 'bytes, Oxygen', ver)
