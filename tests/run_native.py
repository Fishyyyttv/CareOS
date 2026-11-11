"""Build and boot the native-app integration suite in QEMU (Linux/WSL).
Uses a separate ISO and a fresh temporary test disk. Leaves logs in build/native-smoke/.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
build = root / 'build/native-smoke'
iso = build / 'iso'
(iso / 'boot/grub').mkdir(parents=True, exist_ok=True)

def run(*cmd):
    subprocess.run(cmd, cwd=root, check=True)

run('make', '-j4', 'CRASH_TEST=1', 'kernel/kernel.elf', 'native-apps', 'build/host/test_elf_image', 'build/host/test_term_cmds')
run(str(root / 'build/host/test_elf_image'))
run(str(root / 'build/host/test_term_cmds'))
apps = [root / 'sdk/build/hello.elf', root / 'sdk/build/wc.elf']
for name in ['check', 'crash', 'invalid', 'spin', 'divzero', 'gpf', 'stackovf', 'kwrite', 'fdleak', 'kfault0', 'kfault1']:
    run('make', '-C', 'sdk', f'APP={name}', f'SOURCE=../tests/native/{name}.c', f'OUT={build}/apps')
    apps.append(build / 'apps' / (name + '.elf'))
run(sys.executable, 'tools/stage-native.py', '--iso', str(iso), *map(str, apps))
run('objcopy', '--strip-debug', 'kernel/kernel.elf', str(iso / 'boot/kernel.elf'))
(iso / 'boot/grub/grub.cfg').write_text('''set timeout=0
set default=0
menuentry "Native app tests" {
    multiboot2 /boot/kernel.elf native-selftest
    source /boot/native.cfg
    boot
}
''')
with (build / 'iso.log').open('w') as log:
    subprocess.run(['grub-mkrescue', '-o', str(build / 'test.iso'), str(iso)],
                   check=True, stdout=log, stderr=subprocess.STDOUT)
with tempfile.NamedTemporaryFile(prefix='careos-sdk-', suffix='.img') as disk:
    disk.truncate(64 * 1024 * 1024)
    disk.flush()
    run('mke2fs', '-q', '-t', 'ext2', '-b', '1024', '-I', '128', '-F', disk.name, str(64 * 1024 - 54))
    command = ['qemu-system-x86_64', '-m', '4096M', '-smp', '1',
            '-accel', 'tcg', '-cpu', 'max', '-cdrom', str(build / 'test.iso'),
            '-display', 'none', '-serial', 'stdio', '-monitor', 'none', '-no-reboot',
            '-drive', f'file={disk.name},format=raw,if=ide,index=0',
            '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
    for name, marker in [('qemu', 'ALL PASSED'), ('reboot', 'PERSISTENCE PASSED')]:
        log_path = build / (name + '.log')
        with log_path.open('w') as log:
            try:
                result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=420)
            except subprocess.TimeoutExpired:
                print(log_path.read_text()[-8000:])
                raise SystemExit('Native app tests timed out')
        text = log_path.read_text()
        print(text[-12000:])
        if result.returncode != 1 or f'[native-test] {marker}' not in text:
            raise SystemExit(f'Native app tests failed (QEMU exit {result.returncode})')
print('Native app integration suite passed.')
