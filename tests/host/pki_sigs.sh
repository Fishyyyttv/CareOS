#!/bin/bash
# Make the signature fixtures test_pki.c checks (throwaway keys; only the
# certificate, the message and the signature are kept). Run inside WSL.
cd "$(dirname "$0")/pki" || exit 1
t=$(mktemp -d)
head -c 130 /dev/urandom > msg.bin
ec() {  # name curve hash
    openssl ecparam -name "$2" -genkey -noout -out "$t/k.pem"
    openssl req -new -x509 -key "$t/k.pem" -subj "/CN=test" -days 3650 -outform DER -out "$1.crt" 2>/dev/null
    openssl dgst "-$3" -sign "$t/k.pem" -out "$1.sig" msg.bin
}
rsa() { # name bits hash saltlen
    openssl genrsa -out "$t/k.pem" "$2" 2>/dev/null
    openssl req -new -x509 -key "$t/k.pem" -subj "/CN=test" -days 3650 -outform DER -out "$1.crt" 2>/dev/null
    openssl dgst "-$3" -sigopt rsa_padding_mode:pss -sigopt "rsa_pss_saltlen:$4" -sign "$t/k.pem" -out "$1.sig" msg.bin
}
ec p256 prime256v1 sha256
ec p384 secp384r1 sha384
rsa rsa2048-256 2048 sha256 32
rsa rsa3072-384 3072 sha384 48
rsa rsa4096-512 4096 sha512 64
rsa rsa2049-256 2049 sha256 32
rm -rf "$t"
ls -la
