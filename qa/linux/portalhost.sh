#!/bin/bash
# CareOS's file portal on this PC's own message bus, asked by GLib and GTK as programs do.
set -u; B= P=
cd "$(dirname "$0")/../.."; D=$(mktemp -d); bad=0; trap 'kill $B $P 2>/dev/null; rm -rf "$D"' EXIT
gcc -g -O1 -fsanitize=address,undefined -DHOST_TEST -Iinclude -Wall -Wextra -o "$D/portal" tests/host/portal_host.c kernel/linux/portal.c || exit 1
export DBUS_SESSION_BUS_ADDRESS=unix:path=$D/bus
dbus-daemon --session --address="$DBUS_SESSION_BUS_ADDRESS" --nofork --nopidfile 2>/dev/null & B=$!
for i in $(seq 50); do [ -S "$D/bus" ] && break; sleep 0.05; done
"$D/portal" "$D/bus" > "$D/log" 2>&1 & P=$!
for i in $(seq 50); do grep -q ready "$D/log" && break; sleep 0.05; done
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: $2"; bad=1; fi; }
C="gdbus call --session -d org.freedesktop.portal.Desktop -o /org/freedesktop/portal/desktop -m"
check version "$($C org.freedesktop.DBus.Properties.Get org.freedesktop.portal.FileChooser version)" '(<uint32 4>,)'
check all "$($C org.freedesktop.DBus.Properties.GetAll org.freedesktop.portal.FileChooser)" "({'version': <uint32 4>},)"
check settings "$($C org.freedesktop.portal.Settings.ReadAll '[]' 2>&1 | grep -c UnknownMethod)" 1
check register "$($C org.freedesktop.host.portal.Registry.Register com.example.App '@a{sv} {}' 2>&1)" '()'
check introspect "$(gdbus introspect --session -d org.freedesktop.portal.Desktop -o /org/freedesktop/portal/desktop | grep -c 'OpenFile\|SaveFile')" 2
python3 - > "$D/py" 2>&1 <<'PY'
import gi
from gi.repository import Gio, GLib
bus = Gio.bus_get_sync(Gio.BusType.SESSION); me = bus.get_unique_name()[1:].replace('.', '_'); n = 0
def ask(m, title, close=False, **o):
    global n; n += 1; loop = GLib.MainLoop(); got = []
    path = f'/org/freedesktop/portal/desktop/request/{me}/t{n}'
    s = bus.signal_subscribe('org.freedesktop.portal.Desktop', 'org.freedesktop.portal.Request', 'Response', path, None, 0, lambda *a: (got.append(a[5].unpack()), loop.quit()))
    o['handle_token'] = GLib.Variant('s', f't{n}')
    h = bus.call_sync('org.freedesktop.portal.Desktop', '/org/freedesktop/portal/desktop', 'org.freedesktop.portal.FileChooser', m, GLib.Variant('(ssa{sv})', ('wayland:x', title, o)), None, 0, 3000, None).unpack()[0]
    assert h == path, h
    if close: bus.call_sync('org.freedesktop.portal.Desktop', path, 'org.freedesktop.portal.Request', 'Close', None, None, 0, 3000, None); GLib.timeout_add(300, loop.quit)
    else: GLib.timeout_add(3000, loop.quit)
    loop.run(); bus.signal_unsubscribe(s); print(title, got)
F = GLib.Variant('a(sa(us))', [('Pictures', [(0, '*.png'), (1, 'image/jpeg')]), ('All', [(0, '*')])])
ask('OpenFile', 'one', multiple=GLib.Variant('b', True), filters=F, accept_label=GLib.Variant('s', '_Pick'), odd=GLib.Variant('a{s(iad)}', {'x': (1, [2.0])}))
ask('OpenFile', 'cancel', filters=F, current_filter=GLib.Variant('(sa(us))', ('All', [(0, '*')])))
ask('OpenFile', 'never', close=True, directory=GLib.Variant('b', True), current_folder=GLib.Variant('ay', b'/careos/home/u\0'))
ask('SaveFile', 'save', current_name=GLib.Variant('s', '../x.txt'), current_folder=GLib.Variant('ay', b'/tmp\0'), choices=GLib.Variant('a(ssa(ss)s)', [('a', 'b', [('c', 'd')], 'e')]))
PY
U="{'uris': ['file:///careos/home/u/Pictures/a%20b%C3%A9.png', 'file:///careos/x%231.txt']}"
check answers "$(cat "$D/py")" "one [(0, $U)]
cancel [(1, {})]
never []
save [(0, $U)]"
check questions "$(grep -v ready "$D/log")" "ask save=0 many=1 folder=0 title=one accept=_Pick name= kind=Pictures at= pats=*.png|image/jpeg|
ask save=0 many=0 folder=0 title=cancel accept= name= kind=All at= pats=
ask save=0 many=0 folder=1 title=never accept= name= kind= at=/careos/home/u pats=
withdrawn that
ask save=1 many=0 folder=0 title=save accept= name=.._x.txt kind= at=/tmp pats="
kill -0 $P 2>/dev/null || { echo "FAIL  it ended"; tail -5 "$D/log"; bad=1; }
exit $bad
