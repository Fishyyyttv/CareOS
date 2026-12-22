#!/bin/bash
# One HTTP request on stdin, the answer on stdout: the web server of the QA machines (QEMU's guestfwd).
read -r _ path _; while read -r l && [ "$l" != $'\r' ] && [ -n "$l" ]; do :; done
case $path in
  /file.bin) printf 'HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Disposition: attachment; filename="file.bin"\r\nContent-Length: 320000\r\nConnection: close\r\n\r\n'
             s='careos! '; for i in 1 2 3; do s="$s$s$s$s$s$s$s$s$s$s"; done; for i in $(seq 40); do printf %s "$s"; done ;;
  *) b="<!doctype html><title>Page $path</title><h1>$path</h1><input id=q autofocus><p>$(seq -s '<p>line ' 200)"
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
esac
