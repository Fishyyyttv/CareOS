"""Mark a binary linked for the CareOS ABI; never converts foreign executables."""
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
data = bytearray(path.read_bytes())
if len(data) < 13 or data[:7] != b'\x7fELF\x02\x01\x01':
    raise SystemExit('expected a little-endian ELF64 executable')
data[8:13] = b'CARE\x01'
path.write_bytes(data)
