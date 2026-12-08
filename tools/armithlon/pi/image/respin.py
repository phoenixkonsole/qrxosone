#!/usr/bin/env python3
"""A new Pi 4 image from an earlier one, without rebuilding the kernel, Mesa and the 32-bit system.

The kernel, the Pi firmware, the userland from Ubuntu and the 32-bit QRX OS One tree come from BASE;
everything that changed since comes from the repository or the arguments:
  - the appliance's files (rootfs/ here: init scripts, session, settings service, App Store, logs)
    and qrx-console (../console), built static here
  - config.txt, cmdline.txt, qrx.txt (boot/ here)
  - the engines (--engine32 qrx68100_full_run, --engine64 qrx_ec64_run, both AArch64)
  - QRX OS One 64 (--qrx64: the qrxos64 directory of the prebuilt-toolchains archive
    qrxos64-desktop-*.tar.xz, kickstart/ and System64/): its kernel to QRXBOOT/qrx64, its system
    to /data/qrx64 (booted through hostfs, so the App Store installs into it); --extra64-c adds
    m68k64 programs to its C: when it lacks them
  - apps installed in advance (--apps DIR of .tar.xz archives): only archives whose SHA-256 is in
    the image's App Store catalog, each into the system its catalog line names (m68k: /data/Apps,
    m68k64: /data/qrx64/Apps), marked with its version as the App Store does
  - programs of developer mode (--debs: unpacked Ubuntu arm64 packages: dropbear, sftp-server,
    rsync, gdbserver) with the libraries they load that BASE lacks

  respin.py --base BASE.img.xz --engine32 E32 --engine64 E64 --qrx64 DIR [--extra64-c DIR]
            [--apps DIR] [--debs DIR] --version TEXT --out OUT.img
Needs mtools, debugfs, mkfs.ext4, mkfs.vfat, sfdisk, xz and aarch64-linux-gnu-gcc (and -readelf).
"""
import argparse, hashlib, os, shutil, stat, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]


def run(*a, **k):
    return subprocess.run([str(x) for x in a], check=True, **k)


def sha256(p):
    h = hashlib.sha256()
    with open(p, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def needed(elf):
    out = subprocess.run(['aarch64-linux-gnu-readelf', '-d', str(elf)], capture_output=True, text=True).stdout
    return [l.split('[')[1].split(']')[0] for l in out.splitlines() if '(NEEDED)' in l]


LIBDIRS = ['usr/lib/aarch64-linux-gnu', 'lib/aarch64-linux-gnu', 'usr/lib']


def add_with_libs(src_root, rel, root):
    """copy src_root/rel to root/rel and every library it loads that root lacks, from src_root"""
    dst = root / rel
    if Path(src_root).resolve() != Path(root).resolve():
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_root / rel, dst)
    todo = [dst]
    while todo:
        for lib in needed(todo.pop()):
            if any((root / d / lib).exists() for d in LIBDIRS):
                continue
            for d in LIBDIRS:
                s = src_root / d / lib
                if s.exists():
                    t = root / 'usr/lib/aarch64-linux-gnu' / lib
                    shutil.copy2(s.resolve(), t)
                    todo.append(t)
                    print(f'  + {lib} (for {rel})')
                    break
            else:
                sys.exit(f'{lib} for {rel} not found')


def overlay(src, dst):
    """src's tree over dst: files and links replace what is there"""
    for d, dirs, files in os.walk(src):
        rel = Path(d).relative_to(src)
        (dst / rel).mkdir(parents=True, exist_ok=True)
        for n in files + [x for x in dirs if (Path(d) / x).is_symlink()]:
            s, t = Path(d) / n, dst / rel / n
            if t.is_symlink() or t.is_file():
                t.unlink()
            if s.is_symlink():
                os.symlink(os.readlink(s), t)
            else:
                shutil.copy2(s, t)


def main():
    ap = argparse.ArgumentParser()
    for a in ('--base', '--engine32', '--engine64', '--qrx64', '--version', '--out'):
        ap.add_argument(a, required=True)
    ap.add_argument('--extra64-c')
    ap.add_argument('--apps')
    ap.add_argument('--debs')
    o = ap.parse_args()
    out = Path(o.out).resolve()
    W = Path(tempfile.mkdtemp(prefix='respin-', dir=out.parent))
    try:
        # ---- the earlier image: its two partitions
        raw = W / 'base.img'
        with open(raw, 'wb') as f:
            run('xz', '-dc', o.base, stdout=f)
        parts = [l for l in subprocess.run(['sfdisk', '-d', raw], capture_output=True, text=True,
                                           check=True).stdout.splitlines() if 'start=' in l]
        geo = [(int(l.split('start=')[1].split(',')[0]), int(l.split('size=')[1].split(',')[0])) for l in parts]
        boot, root = W / 'boot', W / 'root'
        boot.mkdir(); root.mkdir()
        bimg = W / 'boot.vfat'
        run('dd', f'if={raw}', f'of={bimg}', 'bs=512', f'skip={geo[0][0]}', f'count={geo[0][1]}', 'status=none')
        run('mcopy', '-s', '-n', '-i', bimg, '::/*', boot)
        rimg = W / 'root.ext4'
        run('dd', f'if={raw}', f'of={rimg}', 'bs=512', f'skip={geo[1][0]}', f'count={geo[1][1]}', 'status=none')
        run('debugfs', '-R', f'rdump / {root}', rimg, stderr=subprocess.DEVNULL)
        raw.unlink(); bimg.unlink(); rimg.unlink()
        for d in ('lost+found',):
            shutil.rmtree(root / d, ignore_errors=True)

        # ---- the appliance's files and the tools of developer mode
        overlay(HERE / 'rootfs', root)
        llama, ares = REPO / 'tools/llama', REPO / 'tools/aresav'
        (root / 'qrx/aura').mkdir(parents=True, exist_ok=True)
        shutil.copy2(llama / 'host/aura-models', root / 'qrx/aura/models')
        shutil.copy2(llama / 'aura/models.tsv', root / 'qrx/aura/models.tsv')
        (root / 'qrx/ares').mkdir(parents=True, exist_ok=True)
        shutil.copy2(ares / 'host/ares-signatures', root / 'qrx/ares/signatures')
        run('aarch64-linux-gnu-gcc', '-static', '-Os', '-Wall', '-o', root / 'usr/sbin/qrx-console',
            HERE.parent / 'console/qrx-console.c')
        if o.debs:
            d = Path(o.debs)
            for rel in ('usr/sbin/dropbear', 'usr/bin/dropbearkey', 'usr/bin/dbclient', 'usr/lib/openssh/sftp-server',
                        'usr/bin/rsync', 'usr/bin/gdbserver'):
                add_with_libs(d, rel, root)
            (root / 'usr/libexec').mkdir(parents=True, exist_ok=True)
            # dropbear finds sftp-server at OpenSSH's path
            sl = root / 'usr/libexec/sftp-server'
            sl.exists() or os.symlink('/usr/lib/openssh/sftp-server', sl)
        for f in ('etc/init.d/rcS', 'etc/init.d/rcK', 'qrx/session', 'qrx/netctl', 'qrx/appstore/store',
                  'qrx/aura/models', 'qrx/ares/signatures', 'usr/share/udhcpc/default.script'):
            p = root / f
            p.chmod(p.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        for p in (root / 'usr/sbin').glob('qrx-*'):
            p.chmod(0o755)
        (root / 'etc/qrx/version').write_text(o.version + '\n')
        for f in ('etc/qrx/grown', 'etc/qrx/grow-fs', 'etc/qrx/boots', 'etc/machine-id', 'qrx/System/hostfs-boot-marker.txt'):
            (root / f).unlink(missing_ok=True)

        # ---- the engines
        shutil.copy2(o.engine32, root / 'qrx/bin/armithlon')
        shutil.copy2(o.engine64, root / 'qrx/bin/armithlon64')
        for e in ('armithlon', 'armithlon64'):
            add_with_libs(root, f'qrx/bin/{e}', root)

        # ---- QRX OS One 64: kernel and kickstart on QRXBOOT, the system on the Linux partition
        q = Path(o.qrx64)
        shutil.rmtree(boot / 'qrx64', ignore_errors=True)
        shutil.copytree(q / 'kickstart', boot / 'qrx64')
        (boot / 'QRXOS64.img').unlink(missing_ok=True)
        s64 = root / 'data/qrx64'
        shutil.rmtree(s64, ignore_errors=True)
        shutil.copytree(q / 'System64', s64, symlinks=True)
        if o.extra64_c:
            for f in sorted(Path(o.extra64_c).iterdir()):
                if not (s64 / 'C' / f.name).exists():
                    shutil.copy2(f, s64 / 'C' / f.name)
                    print(f'  + QRX OS One 64 C:{f.name}')
        (s64 / 'Apps').mkdir(exist_ok=True)

        # ---- apps in advance, only with the catalog's checksum
        if o.apps:
            cat = {}
            for l in (root / 'qrx/appstore/catalog.tsv').read_text().splitlines():
                if l.startswith('#') or not l.strip():
                    continue
                f = l.split('\t')
                cat[f[7]] = (f[0], f[4], f[13] if len(f) > 13 and f[13] else 'm68k')
            for a in sorted(Path(o.apps).glob('*.tar.xz')):
                h = sha256(a)
                if h not in cat:
                    print(f'  ! {a.name}: not in the catalog, left out'); continue
                aid, ver, arch = cat[h]
                dst = (s64 if arch == 'm68k64' else root / 'data') / 'Apps'
                dst.mkdir(parents=True, exist_ok=True)
                tmp = W / ('app-' + aid); tmp.mkdir()
                run('tar', '-xJf', a, '-C', tmp)
                src = tmp / aid if (tmp / aid).is_dir() and len(list(tmp.iterdir())) == 1 else tmp
                shutil.rmtree(dst / aid, ignore_errors=True)
                shutil.move(str(src), dst / aid)
                (dst / aid / '.qrx-store').write_text(ver + '\n')
                shutil.rmtree(tmp, ignore_errors=True)
                print(f'  + app {aid} {ver} ({arch}) -> /{(dst / aid).relative_to(root)}')

        # ---- boot partition files
        for f in ('config.txt', 'cmdline.txt', 'qrx.txt'):
            shutil.copy2(HERE / 'boot' / f, boot / f)
        (boot / 'qrx-version.txt').write_text(o.version + '\n')

        # ---- the image, as mkimage.sh lays it out (kernel dir = the boot files themselves)
        kd = W / 'kernel'; fw = W / 'fw'
        kd.mkdir(); fw.mkdir()
        (kd / 'overlays').mkdir()
        shutil.copy2(boot / 'kernel8.img', kd); shutil.copy2(boot / 'bcm2711-rpi-4-b.dtb', kd)
        for f in (boot / 'overlays').iterdir():
            shutil.copy2(f, kd / 'overlays')
        shutil.copy2(boot / 'start4.elf', fw); shutil.copy2(boot / 'fixup4.dat', fw)
        run('bash', HERE / 'mkimage.sh', root, kd, fw, out, boot / 'qrx64', '-',
            boot / 'qrx-version.txt')
    finally:
        shutil.rmtree(W, ignore_errors=True)


main()
