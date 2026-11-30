"""Syntax-check the rdp/ sources with the CUBESHELL_HAVE_FREERDP* defines stripped.

That configuration (CUBESHELL_WITH_RDP=ON but FreeRDP not found -> command-line
fallback backend) is a supported build that neither build/ nor build-rdp/ covers.
Flags are lifted from build-rdp's compile_commands.json with the FreeRDP defines
removed, so the #ifdef-free paths get compiled at least once.
"""
import json
import shlex
import subprocess

cc = json.load(open('build-rdp/compile_commands.json'))
rc = 0
for name in ['RdpClipboard.cpp', 'RdpClient.cpp', 'RdpPanel.cpp']:
    entry = next(x for x in cc if x['file'].endswith('rdp/' + name))
    args, out, skip = shlex.split(entry['command']), [], False
    for a in args:
        if skip:
            skip = False
            continue
        if a == '-o':
            skip = True
            continue
        if 'CUBESHELL_HAVE_FREERDP' in a or a == '-c':
            continue
        out.append(a)
    out.append('-fsyntax-only')
    r = subprocess.run(out, cwd=entry['directory'], capture_output=True, text=True)
    print(name, 'OK' if r.returncode == 0 else 'FAIL')
    if r.returncode:
        rc = 1
        print(r.stderr[-4000:])
raise SystemExit(rc)
