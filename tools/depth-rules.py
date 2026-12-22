"""Update the standalone reader allowlist after source review."""
import json
from pathlib import Path
import sys

rules = []
for s in json.loads(Path('config/bathymetry.json').read_text()):
    if s['redistribution'] != 'approved':
        continue
    mask = sum(1 << i for i,levels in enumerate(s['bands']) if levels)
    fields = [s['dataset'],s['datum'],mask,s['region'],s['sha256']]
    if 'rasterSha256' in s:
        fields.append(s['rasterSha256'])
    rules.append('    {' + ','.join(map(json.dumps,fields)) + '},')
path = Path('src/reader.cpp')
text = path.read_text()
start = text.index('\n',text.index('// BEGIN generated bathymetry rules'))
end = text.index('    // END generated bathymetry rules')
new = text[:start]+'\n'+'\n'.join(rules)+'\n'+text[end:]
if '--check' in sys.argv:
    if new != text:
        sys.exit('Run python3 tools/depth-rules.py')
else:
    path.write_text(new)
