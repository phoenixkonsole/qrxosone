#!/usr/bin/env python3
"""A new Pi 4 image from an earlier one, without rebuilding the kernel, Mesa and the 32-bit system.

The kernel, the Pi firmware, the userland from Ubuntu and the 32-bit QRX OS One tree come from BASE;
everything that changed since comes from the repository or the arguments:
  - the appliance's files (rootfs/ here: init scripts, session, settings service, App Store, logs)
    and qrx-console (../console), built static here
  - config.txt, cmdline.txt, qrx.txt (boot/ here)
  - the system as an update slot (qrx-update): /data/system/slots/VERSION gets both engines
    (--engine32 qrx68100_full_run, --engine64 qrx_ec64_run, both AArch64), the 32-bit system
    (the base's, or --system32 DIR with System/, aros-rom.bin, aros-ext.bin, boot.adf), QRX OS One
    64 (--qrx64: kickstart/ and System64/, booted through hostfs; also to QRXBOOT/qrx64) and the
    USERDATA list; /qrx's files point into it. --extra64-c adds m68k64 programs to its C: when it
    lacks them. --slot-out DIR copies the slot for make-update.sh, --update-pub the channel's key.
  - apps installed in advance (--apps DIR of .tar.xz archives): only archives whose SHA-256 is in
    the image's App Store catalog, each into the system its catalog line names (m68k: /data/Apps,
    m68k64: /data/user/Apps64, SYS:Apps in QRX OS One 64), marked with its version as the App Store does
  - audio, storage and developer tools (--debs: unpacked Ubuntu arm64 packages:
    bluez-alsa-utils, libasound2-plugin-bluez, util-linux, dropbear,
    sftp-server, rsync, gdbserver, f2fs-tools with libblkid and libuuid) with the libraries they load that BASE lacks

  respin.py --base BASE.img.xz --engine32 E32 --engine64 E64 --qrx64 DIR [--qrx64-move] [--extra64-c DIR]
            [--apps DIR] [--debs DIR] [--system32 DIR] [--update-pub PEM] [--slot-out DIR]
            --version TEXT --out OUT.img
Needs mtools, debugfs, mkfs.ext4, mkfs.vfat, sfdisk, xz and aarch64-linux-gnu-gcc (and -readelf).
"""
import argparse, hashlib, os, re, shutil, stat, subprocess, sys, tempfile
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
        # Replace BusyBox applet links without following them into the build host.
        if dst.is_symlink():
            dst.unlink()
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
    ap.add_argument('--qrx64-move', action='store_true',
                    help='move --qrx64 DIR/System64 into the image instead of copying it (saves its size on disk)')
    ap.add_argument('--debs')
    ap.add_argument('--system32', help='a 32-bit system to use instead of the base image\'s: '
                    'a directory with System/, aros-rom.bin, aros-ext.bin, boot.adf')
    ap.add_argument('--update-pub', help='the public key of the update channel (Ed25519 PEM)')
    ap.add_argument('--slot-out', help='also copy the system slot here (for make-update.sh)')
    ap.add_argument('--slot-version', help='the slot\'s version for qrx-update (letters, digits, . _ -; '
                    'default: the last word of --version, e.g. 2026-12-08)')
    o = ap.parse_args()
    sv = o.slot_version or o.version.split()[-1]
    if not re.fullmatch(r'[0-9A-Za-z._-]{1,40}', sv):
        sys.exit(f'bad slot version {sv!r}: give --slot-version')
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
        # remote control (qrx-pi from a Mac) and the update's signature check (the image's libcrypto)
        run('aarch64-linux-gnu-gcc', '-static', '-O2', '-Wall', '-o', root / 'usr/sbin/qrx-remote',
            HERE.parent / 'remote/qrx-remote.c')
        run('aarch64-linux-gnu-gcc', '-O2', '-Wall', '-o', root / 'usr/sbin/qrx-verify',
            HERE.parent / 'update/qrx-verify.c', '-lcrypto')
        if o.update_pub:
            shutil.copy2(o.update_pub, root / 'etc/qrx/update.pub')
        if o.debs:
            d = Path(o.debs)
            for rel in ('usr/bin/bluealsa', 'usr/sbin/blkid',
                        'usr/lib/aarch64-linux-gnu/alsa-lib/libasound_module_pcm_bluealsa.so',
                        'usr/lib/aarch64-linux-gnu/alsa-lib/libasound_module_ctl_bluealsa.so',
                        'etc/alsa/conf.d/20-bluealsa.conf', 'usr/share/dbus-1/system.d/bluealsa.conf',
                        'usr/sbin/dropbear', 'usr/bin/dropbearkey', 'usr/bin/dbclient', 'usr/lib/openssh/sftp-server',
                        'usr/bin/rsync', 'usr/bin/gdbserver', 'sbin/mkfs.f2fs', 'sbin/fsck.f2fs'):
                add_with_libs(d, rel, root)
                if rel.startswith('sbin/') and (root / 'sbin').resolve() != (root / 'usr/sbin').resolve():
                    # F2FS tools (for the data partition, qrx-grow) where the scripts look: /usr/sbin
                    shutil.move(str(root / rel), root / 'usr' / rel)
            (root / 'usr/libexec').mkdir(parents=True, exist_ok=True)
            # dropbear finds sftp-server at OpenSSH's path
            sl = root / 'usr/libexec/sftp-server'
            os.path.lexists(sl) or os.symlink('/usr/lib/openssh/sftp-server', sl)
        for f in ('etc/init.d/rcS', 'etc/init.d/rcK', 'qrx/session', 'qrx/netctl', 'qrx/appstore/store',
                  'qrx/aura/models', 'qrx/ares/signatures', 'usr/share/udhcpc/default.script'):
            p = root / f
            p.chmod(p.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        for p in (root / 'usr/sbin').glob('qrx-*'):
            p.chmod(0o755)
        (root / 'etc/qrx/version').write_text(o.version + '\n')
        for f in ('etc/qrx/grown', 'etc/qrx/grow-fs', 'etc/qrx/boots', 'etc/machine-id', 'qrx/System/hostfs-boot-marker.txt'):
            (root / f).unlink(missing_ok=True)

        # ---- the system as an update slot (qrx-update): /data/system/slots/VERSION holds the
        # engines, both systems and the kickstart; /data/user what is the user's
        sys_d = root / 'data/system'
        shutil.rmtree(sys_d, ignore_errors=True)
        slot = sys_d / 'slots' / sv
        (slot / 'bin').mkdir(parents=True)
        shutil.copy2(o.engine32, slot / 'bin/armithlon')
        shutil.copy2(o.engine64, slot / 'bin/armithlon64')
        for e in ('armithlon', 'armithlon64'):
            add_with_libs(root, str((slot / 'bin' / e).relative_to(root)), root)
        s32 = Path(o.system32) if o.system32 else root / 'qrx'
        for f in ('aros-rom.bin', 'aros-ext.bin', 'boot.adf'):
            shutil.copy2(s32 / f, slot / f)
        shutil.copytree(s32 / 'System', slot / 'System', symlinks=True)
        (slot / 'System/hostfs-boot-marker.txt').unlink(missing_ok=True)
        # the image's own /qrx (the start before any slot) points into this slot
        for f in ('System', 'aros-rom.bin', 'aros-ext.bin', 'boot.adf', 'bin/armithlon', 'bin/armithlon64'):
            p = root / 'qrx' / f
            if p.is_dir() and not p.is_symlink():
                shutil.rmtree(p)
            else:
                p.unlink(missing_ok=True)
            os.symlink('/' + str((slot / f).relative_to(root)), p)
        (slot / 'VERSION').write_text(sv + '\n')
        users = ['System64/Apps Apps64', 'System64/Home Home64']
        if (slot / 'System/Prefs/Env-Archive').is_dir():
            users.append('System/Prefs/Env-Archive Prefs32')
        (slot / 'USERDATA').write_text('# PATH-IN-SLOT NAME: /data/user/NAME is mounted there\n' + '\n'.join(users) + '\n')
        (sys_d / 'state').write_text(f'current={sv}\n')
        user = root / 'data/user'
        for n in ('Apps64', 'Home64'):
            (user / n).mkdir(parents=True, exist_ok=True)

        # ---- QRX OS One 64: kernel and kickstart in the slot (and on QRXBOOT as before)
        q = Path(o.qrx64)
        shutil.rmtree(boot / 'qrx64', ignore_errors=True)
        shutil.copytree(q / 'kickstart', boot / 'qrx64')
        shutil.copytree(q / 'kickstart', slot / 'qrx64')
        (boot / 'QRXOS64.img').unlink(missing_ok=True)
        shutil.rmtree(root / 'data/qrx64', ignore_errors=True)
        s64 = slot / 'System64'
        if o.qrx64_move:      # the tree is used up (a build host short of disk): moved, not copied
            shutil.move(str(q / 'System64'), str(s64))
        else:
            shutil.copytree(q / 'System64', s64, symlinks=True)
        ss = s64 / 'S/Startup-Sequence'
        if 'qrx-booted' not in ss.read_text(errors='replace'):
            with open(ss, 'a') as f:
                f.write('; the desktop is up: the Pi\'s update guard (qrx-update good) takes this version as working\n'
                        'Echo >SYS:T/qrx-booted "ok"\n')
        (s64 / 'T').mkdir(exist_ok=True)
        if o.extra64_c:
            for f in sorted(Path(o.extra64_c).iterdir()):
                if not (s64 / 'C' / f.name).exists():
                    shutil.copy2(f, s64 / 'C' / f.name)
                    print(f'  + QRX OS One 64 C:{f.name}')
        (s64 / 'Apps').mkdir(exist_ok=True); (s64 / 'Home').mkdir(exist_ok=True)
        # programs shipped with the system (distfiles/: SYS:Apps/<platform>/...) would be hidden by
        # the user's Apps64 mounted on System64/Apps: they move to System64/AppsShipped, and the
        # session mounts each platform drawer back into APPS: (rootfs/qrx/session)
        # our ports the bundle has installed in advance (SYS:Apps/<id> with .qrx-store) belong to the
        # user's Apps64 instead, where the App Store keeps and updates them
        for d in [d for d in (s64 / 'Apps').iterdir() if (d / '.qrx-store').is_file()]:
            (user / 'Apps64').mkdir(parents=True, exist_ok=True)
            shutil.rmtree(user / 'Apps64' / d.name, ignore_errors=True)
            shutil.move(str(d), str(user / 'Apps64' / d.name))
            print(f'  + port {d.name} -> /data/user/Apps64')
        shipped = [d for d in (s64 / 'Apps').iterdir() if d.is_dir()]
        if shipped:
            (s64 / 'AppsShipped').mkdir(exist_ok=True)
            for d in shipped:
                shutil.move(str(d), str(s64 / 'AppsShipped' / d.name))
                print(f'  + shipped programs: APPS:{d.name}')

        # ---- apps in advance, only with the catalog's checksum
        if o.apps:
            # QRX OS One 64 ports (parts over 95 MB joined), listed in the start menu's All Apps
            sys.path.insert(0, str(HERE.parent.parent / 'appstore'))
            import preinstall
            preinstall.install(o.apps, root / 'qrx/appstore/catalog.tsv', user / 'Apps64', 'm68k64',
                               s64 / 'S/QRXApps.tsv', log=lambda m: None)
            for e in sorted((user / 'Apps64').glob('*/.qrx-store')):
                print(f'  + app {e.parent.name} {e.read_text().strip()} (m68k64) -> /data/user/Apps64')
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
                if arch == 'm68k64':
                    continue
                dst = user / 'Apps64' if arch == 'm68k64' else root / 'data/Apps'
                dst.mkdir(parents=True, exist_ok=True)
                tmp = W / ('app-' + aid); tmp.mkdir()
                run('tar', '-xJf', a, '-C', tmp)
                src = tmp / aid if (tmp / aid).is_dir() and len(list(tmp.iterdir())) == 1 else tmp
                shutil.rmtree(dst / aid, ignore_errors=True)
                shutil.move(str(src), dst / aid)
                (dst / aid / '.qrx-store').write_text(ver + '\n')
                shutil.rmtree(tmp, ignore_errors=True)
                print(f'  + app {aid} {ver} ({arch}) -> /{(dst / aid).relative_to(root)}')
        if o.slot_out:
            shutil.rmtree(o.slot_out, ignore_errors=True)
            shutil.copytree(slot, o.slot_out, symlinks=True)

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
            boot / 'qrx-version.txt', env=dict(os.environ, QRX_MKIMAGE_FREE_ROOT='1'))
    finally:
        shutil.rmtree(W, ignore_errors=True)


main()
