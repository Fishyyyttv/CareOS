#!/bin/bash
# One HTTP request on stdin, the answer on stdout: the web server of the QA machines (QEMU's guestfwd).
read -r _ path _; while read -r l && [ "$l" != $'\r' ] && [ -n "$l" ]; do :; done
case $path in
  /ready) b='<!doctype html><title>Ready</title><h1>here</h1><script>onload=()=>requestAnimationFrame(()=>requestAnimationFrame(()=>fetch("/drawn")))</script>'      # says when it is drawn: qa/linux/ffready.sh
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
  /drawn) date +%s%3N >> /tmp/wlq/drawn; printf 'HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n' ;;
  /file.bin) printf 'HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Disposition: attachment; filename="file.bin"\r\nContent-Length: 320000\r\nConnection: close\r\n\r\n'
             s='careos! '; for i in 1 2 3; do s="$s$s$s$s$s$s$s$s$s$s"; done; for i in $(seq 40); do printf %s "$s"; done ;;
  /py/dtf|/py/dcdm|/py/spdt|/py/spcdm|/py/watch|/py/spclient|/py/sprtt|/py/spwait|/py/carewrite) f=qa/linux/${path#/py/}.py                       # a script for the machine's own Python
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\nConnection: close\r\n\r\n' $(stat -c %s $f); cat $f ;;
  /use) b='<!doctype html><title>Use</title><style>body{margin:0;font:20px sans-serif}a,input,select,div{display:block;box-sizing:border-box;width:100%;height:100px;margin:0}div{background:linear-gradient(#246,#fc8);height:5000px}</style><a href=/two>A link to page two</a><input id=q placeholder="type here" oninput="document.title=&quot;typed &quot;+value"><select><option>one<option>two<option>three</select><div></div><script>onscroll=()=>{document.title=scrollY>300?"down":"up"}</script>'
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
  /tone) b='<!doctype html><title>Tone</title><style>body{height:2000px}</style><h1>click</h1><script>onclick=()=>{let a=new AudioContext(),o=a.createOscillator();o.frequency.value=440;o.connect(a.destination);o.start();o.stop(a.currentTime+4);let t,c,k;setTimeout(()=>{t=performance.now();c=a.currentTime},1000);setTimeout(()=>{k=((a.currentTime-c)/(performance.now()-t)*1000).toFixed(1)},3000);o.onended=()=>{document.title="over "+k}}</script>'
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
  /full) b='<!doctype html><title>Window</title><style>body{margin:0;height:3000px;background:#246;color:#fff}</style><h1>click</h1><script>onclick=()=>document.documentElement.requestFullscreen();document.onfullscreenchange=()=>{document.title=document.fullscreenElement?"Full":"Window"}</script>'
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
  /pick) b='<!doctype html><title>Pick</title><style>body{margin:0;font:20px sans-serif}input,div,a{display:block;box-sizing:border-box;width:100%;height:100px;margin:0}div{background:#cde}</style><input type=file multiple accept="image/*"><div>drop here</div><a href=/file.bin>file</a><input type=file id=any><script>let d=document,z=d.querySelector("div");async function got(w,f){let s=w+" "+f.length;for(let x of f){let i=await createImageBitmap(x).catch(()=>0);s+=" "+x.type+" "+(i?i.width:x.size)}d.title=s}d.querySelectorAll("input").forEach(i=>{i.onchange=()=>got("picked",i.files);i.oncancel=()=>d.title="cancelled"});z.ondragover=e=>{e.preventDefault();d.title="over"};z.ondragleave=()=>d.title="left";z.ondrop=e=>{e.preventDefault();got("dropped",e.dataTransfer.files)}</script>'
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
  *) b="<!doctype html><title>Page $path</title><h1>$path</h1><input id=q autofocus><p>$(seq -s '<p>line ' 200)"
     printf 'HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' ${#b} "$b" ;;
esac
