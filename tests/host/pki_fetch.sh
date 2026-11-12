#!/bin/bash
# Fetch the certificate chains test_pki.c checks, into tests/host/pki/.
# Each file is [u16 big-endian length][DER]... as the server sent them.
# Run inside WSL from the tree root when the saved chains have expired.
cd "$(dirname "$0")/../.."
mkdir -p tests/host/pki
for h in "$@"; do
    openssl s_client -connect "$h:443" -servername "$h" -showcerts </dev/null 2>/dev/null |
    python3 -c '
import sys, re, base64
pem = sys.stdin.read()
ders = [base64.b64decode(b) for b in re.findall(r"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", pem, re.S)]
sys.stdout.buffer.write(b"".join(len(d).to_bytes(2, "big") + d for d in ders))
' > "tests/host/pki/$h.chain"
    echo "$h: $(stat -c %s "tests/host/pki/$h.chain") bytes"
done
date +%s > tests/host/pki/now.txt
