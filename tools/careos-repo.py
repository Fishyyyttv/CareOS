#!/usr/bin/env python3
"""Build and check a static CareOS package repository (host side).

  python3 tools/careos-repo.py build --out repo/ sdk/packages/hello-pkg \
      sdk/packages/hello-lib prebuilt.care --key s3cret --title "My repo"
  python3 tools/careos-repo.py verify repo/ --key s3cret
  python3 tools/careos-repo.py list repo/

Inputs to `build` are either
  * a .care file (already packed), or
  * a package source directory holding package.ini (key=value lines: name,
    version, description, author, exec, icon, category, permissions, deps)
    plus the files to ship. tools/care-pack.py packs it.

`deps` may carry minimum versions ("hello-lib>=1.0.0,other"). The repository
index keeps them for the resolver; the packed .care gets plain names, because
the on-device installer only checks that each named package is installed.

Output (host this directory with any static web server):
    repo/index.txt                      CAREREPO 1 index (+ optional HMAC)
    repo/pkgs/<name>-<version>.care

Integrity: the index stores each package's SHA-256 and size. With --key the
index ends in "HMAC <hex>" (HMAC-SHA256 over every byte before that line);
put the same secret as key=... in /var/pkg/repo.conf on the device so a
tampered index or hash list is rejected. Keep keys at 64 bytes or fewer.
Serve over HTTPS if you can; CareOS's TLS does not validate certificates yet,
so the key and hashes are what actually protect installs.
"""
import argparse
import hashlib
import hmac
import importlib.util
import re
import sys
from datetime import date
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIELDS = ("name", "version", "description", "author", "exec", "icon",
          "category", "permissions", "deps")
NAME_RE = re.compile(r"^[a-z0-9][a-z0-9_-]{0,30}$")
VER_RE = re.compile(r"^[0-9]+(\.[0-9]+){0,4}$")


def load_care_pack():
    spec = importlib.util.spec_from_file_location("care_pack", HERE / "care-pack.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_header(text):
    """key=value lines of a .care header, up to ---FILES---."""
    lines = text.split("\n")
    if not lines or not lines[0].startswith("CARE"):
        raise ValueError("not a .care file (missing CARE header)")
    out = {}
    for ln in lines[1:]:
        ln = ln.rstrip("\r")
        if ln.startswith("---"):
            break
        if "=" in ln:
            k, v = ln.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def strip_constraints(deps):
    names = []
    for d in (x.strip() for x in deps.split(",")):
        if d:
            names.append(re.split(r"[<>=]", d, 1)[0].strip())
    return ",".join(names)


def read_ini(path):
    fields = {}
    for ln in path.read_text(encoding="utf-8").splitlines():
        ln = ln.strip()
        if not ln or ln.startswith("#") or "=" not in ln:
            continue
        k, v = ln.split("=", 1)
        k = k.strip()
        if k not in FIELDS:
            raise ValueError(f"{path}: unknown field {k!r}")
        fields[k] = v.strip()
    return fields


def pack_dir(src, care_pack):
    ini = src / "package.ini"
    if not ini.is_file():
        raise ValueError(f"{src}: no package.ini")
    fields = read_ini(ini)
    index_deps = fields.get("deps", "")
    if "deps" in fields:
        fields["deps"] = strip_constraints(fields["deps"])
    fields.setdefault("name", src.resolve().name)
    fields.setdefault("version", "1.0.0")
    if "exec" not in fields:
        for cand in ("main", "run", "start"):
            if (src / cand).is_file():
                fields["exec"] = cand
                break
    if "icon" not in fields:
        for cand in sorted(src.glob("icon.*")):
            fields["icon"] = cand.name
            break
    # package.ini is build metadata, not payload
    import tempfile, shutil
    with tempfile.TemporaryDirectory() as td:
        stage = Path(td) / "pkg"
        shutil.copytree(src, stage, ignore=shutil.ignore_patterns("package.ini"))
        text, _, _ = care_pack.build(stage, fields)
    return text.encode("utf-8"), fields, index_deps


def cmd_build(args):
    care_pack = load_care_pack()
    out = Path(args.out)
    pkgdir = out / "pkgs"
    pkgdir.mkdir(parents=True, exist_ok=True)
    entries = {}
    for inp in map(Path, args.inputs):
        if inp.is_dir():
            data, fields, index_deps = pack_dir(inp, care_pack)
        elif inp.is_file():
            data = inp.read_bytes()
            fields = parse_header(data.decode("utf-8"))
            index_deps = fields.get("deps", "")
        else:
            sys.exit(f"no such input: {inp}")
        name, ver = fields.get("name", ""), fields.get("version", "")
        if not NAME_RE.match(name):
            sys.exit(f"{inp}: bad package name {name!r} (lowercase letters, digits, - _)")
        if not VER_RE.match(ver):
            sys.exit(f"{inp}: bad version {ver!r} (dotted numbers, e.g. 1.2.0)")
        if fields.get("exec") is None and not fields.get("exec", ""):
            print(f"warning: {name} has no exec field", file=sys.stderr)
        key = name
        if key in entries and tuple(map(int, entries[key]["version"].split("."))) >= \
                tuple(map(int, ver.split("."))):
            continue                                   # keep the newest per name
        entries[key] = dict(fields, version=ver, deps=index_deps, _data=data)

    if not entries:
        sys.exit("nothing to publish")
    # Remove stale package files this build no longer lists.
    wanted = set()
    for e in entries.values():
        rel = f"pkgs/{e['name']}-{e['version']}.care"
        wanted.add(rel)
        (out / rel).write_bytes(e["_data"])
    for old in pkgdir.glob("*.care"):
        if f"pkgs/{old.name}" not in wanted:
            old.unlink()

    # Check dependencies resolve inside the repo (warn only: a dep may be builtin).
    for e in entries.values():
        for d in filter(None, (x.strip() for x in e["deps"].split(","))):
            dn = re.split(r"[<>=]", d, 1)[0].strip()
            if dn not in entries:
                print(f"warning: {e['name']} depends on {dn!r}, which is not in this repo "
                      f"(fine only if it is preinstalled on the device)", file=sys.stderr)

    lines = ["CAREREPO 1", f"title={args.title}", f"updated={date.today().isoformat()}",
             "---PACKAGES---"]
    for name in sorted(entries):
        e = entries[name]
        lines += ["PKG", f"name={name}", f"version={e['version']}",
                  f"description={e.get('description', '')[:90]}",
                  f"category={e.get('category', '')}",
                  f"file=pkgs/{name}-{e['version']}.care",
                  f"size={len(e['_data'])}",
                  f"sha256={hashlib.sha256(e['_data']).hexdigest()}"]
        if e["deps"]:
            lines.append(f"deps={e['deps']}")
        lines.append("")
    lines.append("---END---")
    body = "\n".join(lines) + "\n"
    if args.key:
        mac = hmac.new(args.key.encode(), body.encode("utf-8"), hashlib.sha256).hexdigest()
        body += f"HMAC {mac}\n"
    (out / "index.txt").write_bytes(body.encode("utf-8"))
    print(f"wrote {out/'index.txt'}: {len(entries)} package(s)"
          f"{', signed' if args.key else ', unsigned'}")
    for name in sorted(entries):
        print(f"  {name} {entries[name]['version']}  {len(entries[name]['_data'])} bytes")
    return 0


def load_index(repo):
    raw = (Path(repo) / "index.txt").read_bytes()
    text = raw.decode("utf-8")
    if not text.startswith("CAREREPO 1"):
        sys.exit("not a CAREREPO 1 index")
    mac = None
    body = text
    m = re.search(r"^HMAC ([0-9a-fA-F]{64})\s*$", text, re.M)
    if m:
        mac = m.group(1).lower()
        body = text[:m.start()]
    pkgs, cur = [], None
    for ln in body.splitlines():
        if ln == "PKG":
            cur = {}
            pkgs.append(cur)
        elif ln.startswith("---"):
            cur = None
        elif "=" in ln and cur is not None:
            k, v = ln.split("=", 1)
            cur[k] = v
    return body, mac, pkgs


def cmd_verify(args):
    body, mac, pkgs = load_index(args.repo)
    bad = 0
    if args.key:
        if mac is None:
            print("FAIL index has no HMAC")
            bad += 1
        elif not hmac.compare_digest(
                mac, hmac.new(args.key.encode(), body.encode("utf-8"), hashlib.sha256).hexdigest()):
            print("FAIL index HMAC mismatch")
            bad += 1
        else:
            print("ok   index HMAC")
    for p in pkgs:
        f = Path(args.repo) / p["file"]
        if not f.is_file():
            print(f"FAIL {p['name']}: missing {p['file']}")
            bad += 1
            continue
        d = f.read_bytes()
        if hashlib.sha256(d).hexdigest() != p["sha256"] or len(d) != int(p["size"]):
            print(f"FAIL {p['name']}: sha256/size mismatch")
            bad += 1
        else:
            print(f"ok   {p['name']} {p['version']}")
    return 1 if bad else 0


def cmd_list(args):
    _, mac, pkgs = load_index(args.repo)
    print(f"{len(pkgs)} package(s), {'signed' if mac else 'unsigned'}")
    for p in pkgs:
        print(f"{p['name']:<20}{p['version']:<10}{p.get('deps', ''):<24}{p.get('description', '')}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build", help="pack inputs and write the repo directory")
    b.add_argument("--out", required=True)
    b.add_argument("--key", help="shared secret for the index HMAC")
    b.add_argument("--title", default="CareOS repository")
    b.add_argument("inputs", nargs="+")
    v = sub.add_parser("verify", help="re-check hashes (and HMAC with --key)")
    v.add_argument("repo")
    v.add_argument("--key")
    l = sub.add_parser("list", help="show what an index offers")
    l.add_argument("repo")
    args = ap.parse_args()
    return {"build": cmd_build, "verify": cmd_verify, "list": cmd_list}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main())
