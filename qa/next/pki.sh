#!/bin/bash
# Host test of certificate checking. Run inside WSL: bash qa/next/pki.sh
cd "$(dirname "$0")/../.."
gcc -O1 -g -DPKI_HOST -fsanitize=address,undefined -Itests/host/stub -Inet \
    -include string.h -include stdlib.h -include stdint.h -Du16=uint16_t \
    -Dkmemcpy=memcpy -Dkmalloc=malloc -Dkfree=free -w \
    -o /tmp/careos-test-pki tests/host/test_pki.c net/pki.c net/sha256.c net/pki_roots.c && /tmp/careos-test-pki
