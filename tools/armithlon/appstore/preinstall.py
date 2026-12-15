#!/usr/bin/env python3
"""Install App Store ports in advance, as the App Store itself would.

    preinstall.py PKGDIR CATALOG APPSDIR [--list QRXApps.tsv] [--arch m68k64]

PKGDIR holds the ports' packages (<id>-<ver>-...tar.xz). A package over the repository's 95 MB limit
lies there in parts (NAME.part00, NAME.part01, ...); they are joined first. Only a package whose
SHA-256 is in CATALOG (the App Store catalog) is installed, and only one built for --arch:
it goes to APPSDIR/<id>, with its version in .qrx-store as the App Store marks it. With --list, each
port gets a line in SYS:S/QRXApps.tsv under "QRX OS One", so the start menu's All Apps tab offers it
(tools/compat/install-distfiles.sh writes the same file for the shipped programs).
Used by tools/armithlon/build-qrxos64.sh and tools/armithlon/pi/image/respin.py.
"""
import argparse, hashlib, os, re, shutil, subprocess, sys, tempfile
from pathlib import Path


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def catalog(path):
    cat = {}
    for l in Path(path).read_text().splitlines():
        if l.startswith('#') or not l.strip():
            continue
        f = l.split('\t')
        if len(f) < 10:
            continue
        cat[f[7]] = {'id': f[0], 'name': f[1], 'ver': f[4], 'launch': f[9] or f[0],
                     'arch': f[13] if len(f) > 13 and f[13] else 'm68k'}
    return cat


def packages(pkgdir, work):
    """the packages of PKGDIR, parts joined into WORK"""
    d = Path(pkgdir)
    out = sorted(d.glob('*.tar.xz'))
    parts = {}
    for p in d.glob('*.tar.xz.part*'):
        m = re.fullmatch(r'(.+\.tar\.xz)\.part(\d+)', p.name)
        if m:
            parts.setdefault(m.group(1), []).append((int(m.group(2)), p))
    for name, ps in sorted(parts.items()):
        if (d / name).exists():
            continue
        j = Path(work) / name
        with open(j, 'wb') as o:
            for _, p in sorted(ps):
                with open(p, 'rb') as i:
                    shutil.copyfileobj(i, o, 1 << 20)
        out.append(j)
    return out


def is_program(p):
    try:
        with open(p, 'rb') as f:
            m = f.read(4)
    except OSError:
        return False
    return m in (b'\x7fELF', b'\x00\x00\x03\xf3')


def install(pkgdir, cat_path, appsdir, arch='m68k64', listfile=None, log=print):
    cat = catalog(cat_path)
    apps = Path(appsdir)
    apps.mkdir(parents=True, exist_ok=True)
    done = []
    with tempfile.TemporaryDirectory(dir=apps.parent) as work:
        for a in packages(pkgdir, work):
            e = cat.get(sha256(a))
            if not e:
                log(f'  ! {a.name}: not in the catalog, left out'); continue
            if e['arch'] != arch:
                log(f'  - {a.name}: built for {e["arch"]}, not {arch}'); continue
            tmp = Path(work) / ('x-' + e['id']); tmp.mkdir()
            subprocess.run(['tar', '-xJf', str(a), '-C', str(tmp)], check=True)
            src = tmp / e['id'] if (tmp / e['id']).is_dir() and len(list(tmp.iterdir())) == 1 else tmp
            dst = apps / e['id']
            shutil.rmtree(dst, ignore_errors=True)
            shutil.move(str(src), str(dst))
            (dst / '.qrx-store').write_text(e['ver'] + '\n')
            shutil.rmtree(tmp, ignore_errors=True)
            done.append(e)
            log(f'  + port {e["id"]} {e["ver"]} -> APPS:{e["id"]}')
    if listfile and done:
        lf = Path(listfile)
        ids = {f'APPS:{e["id"]}' for e in done}
        old = lf.read_text().splitlines() if lf.exists() else ['# platform\tname\tcommand\tdrawer']
        keep = [l for l in old if l.split('\t')[-1] not in ids]
        for e in done:
            start = apps / e['id'] / e['launch']
            cmd = (f'APPS:{e["id"]}/{e["launch"]}' if is_program(start)
                   else f'Execute APPS:{e["id"]}/{e["launch"]}')
            keep.append(f'QRX OS One\t{e["name"]}\t{cmd}\tAPPS:{e["id"]}')
        lf.parent.mkdir(parents=True, exist_ok=True)
        lf.write_text('\n'.join(keep) + '\n')
    return done


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('pkgdir'); ap.add_argument('catalog'); ap.add_argument('appsdir')
    ap.add_argument('--list'); ap.add_argument('--arch', default='m68k64')
    o = ap.parse_args()
    done = install(o.pkgdir, o.catalog, o.appsdir, o.arch, o.list)
    print(f'preinstalled ports: {len(done)}')


if __name__ == '__main__':
    sys.exit(main())
