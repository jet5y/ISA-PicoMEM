# page.html -> web_page.h. Run it after each change of page.html : python mkpage.py
import re, os
here = os.path.dirname(os.path.abspath(__file__))
s = open(os.path.join(here, 'page.html'), encoding='ascii').read()
parts = re.split(r'\{(RESULT|NAME|SOUND|SETUP|DRIVES|UNDO|PATH|ROWS)\}', s)
assert parts[1::2] == ['RESULT', 'NAME', 'SOUND', 'SETUP', 'DRIVES', 'UNDO', 'PATH', 'ROWS']
names = ['page_head', 'page_result', 'page_name', 'page_sound', 'page_setup', 'page_drives', 'page_undo', 'page_path', 'page_tail']
out = ['// Made from page.html by mkpage.py, do not change it here', '#pragma once']
for name, p in zip(names, parts[::2]):
    out.append('static const char %s[] =' % name)
    for l in p.splitlines(True):
        t = l.replace('\\', '\\\\').replace('"', '\\"').replace('??', '?\\?')
        out.append('    "' + (t[:-1] + '\\n' if t.endswith('\n') else t) + '"')
    out[-1] += ';'
open(os.path.join(here, 'web_page.h'), 'w', newline='\n').write('\n'.join(out) + '\n')
print({n: len(p) for n, p in zip(names, parts[::2])})
