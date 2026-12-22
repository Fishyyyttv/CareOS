#!/usr/bin/env python3
"""Make gui/wl/wl_proto.h from Wayland protocol XML files (MIT-licensed; only
names, numbers and signatures are taken).  tools/wlgen.py out.h file.xml..."""
import sys, xml.etree.ElementTree as E
SKIP = {'wl_shell', 'wl_shell_surface', 'wl_fixes'}
CODE = {'int': 'i', 'uint': 'u', 'fixed': 'f', 'string': 's', 'object': 'o', 'new_id': 'n', 'array': 'a', 'fd': 'h'}
ifs = []
for f in sys.argv[2:]:
    for i in E.parse(f).getroot().findall('interface'):
        if i.get('name') not in SKIP: ifs.append(i)
def sig(m):
    s = m.get('since', '1') if m.get('since', '1') != '1' else ''
    for a in m.findall('arg'):
        if a.get('allow-null') == 'true': s += '?'
        if a.get('type') == 'new_id' and not a.get('interface'): s += 'su'
        s += CODE[a.get('type')]
    return s
o = open(sys.argv[1], 'w', newline='\n')
o.write('/* Made by tools/wlgen.py from the Wayland protocol files. Do not edit. */\n#ifndef CAREOS_WL_PROTO_H\n#define CAREOS_WL_PROTO_H\n')
o.write('/* Signatures: [since] then one letter per argument: i u f(ixed) s o n(ew id) a h(fd); ? = may be null. */\n')
o.write('typedef struct { const char *name; unsigned version, nreq; const char *const *req; } wl_iface_t;\nenum {\n')
for i in ifs: o.write('    WLI_%s,\n' % i.get('name'))
o.write('    WLI_COUNT\n};\n')
for i in ifs:
    n = i.get('name')
    for kind, tag in (('REQ', 'request'), ('EV', 'event')):
        ms = i.findall(tag)
        if ms: o.write('enum { ' + ', '.join('%s_%s_%s = %d' % (kind, n, m.get('name'), k) for k, m in enumerate(ms)) + ' };\n')
o.write('#ifdef WL_PROTO_TABLES\n')
for i in ifs:
    r = i.findall('request')
    if r: o.write('static const char *const wlr_%s[] = { %s };\n' % (i.get('name'), ', '.join('"%s"' % sig(m) for m in r)))
o.write('static const wl_iface_t wl_ifaces[WLI_COUNT] = {\n')
for i in ifs:
    r = i.findall('request')
    o.write('    [WLI_%s] = { "%s", %s, %d, %s },\n' % (i.get('name'), i.get('name'), i.get('version'), len(r), 'wlr_' + i.get('name') if r else '0'))
o.write('};\n#endif\n#endif\n')
