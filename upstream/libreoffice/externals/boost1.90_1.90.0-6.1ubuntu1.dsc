-----BEGIN PGP SIGNED MESSAGE-----
Hash: SHA512

Format: 3.0 (quilt)
Source: boost1.90
Binary: libboost1.90-dev, libboost1.90-tools-dev, libboost1.90-all-dev, libboost1.90-doc, libboost-atomic1.90.0, libboost-atomic1.90-dev, libboost-chrono1.90.0, libboost-chrono1.90-dev, libboost-container1.90.0, libboost-container1.90-dev, libboost-context1.90.0, libboost-context1.90-dev, libboost-contract1.90.0, libboost-contract1.90-dev, libboost-coroutine1.90.0, libboost-coroutine1.90-dev, libboost-date-time1.90.0, libboost-date-time1.90-dev, libboost-exception1.90-dev, libboost-fiber1.90.0, libboost-fiber1.90-dev, libboost-filesystem1.90.0, libboost-filesystem1.90-dev, libboost-graph1.90.0, libboost-graph1.90-dev, libboost-graph-parallel1.90.0, libboost-graph-parallel1.90-dev, libboost-iostreams1.90.0, libboost-iostreams1.90-dev, libboost-locale1.90.0, libboost-locale1.90-dev, libboost-log1.90.0, libboost-log1.90-dev, libboost-math1.90.0, libboost-math1.90-dev, libboost-mpi1.90.0, libboost-mpi1.90-dev, libboost-mpi-python1.90.0, libboost-mpi-python1.90-dev,
 libboost-nowide1.90.0, libboost-nowide1.90-dev, libboost-numpy1.90.0, libboost-numpy1.90-dev, libboost-program-options1.90.0, libboost-program-options1.90-dev, libboost-python1.90.0, libboost-python1.90-dev, libboost-random1.90.0, libboost-random1.90-dev, libboost-regex1.90.0, libboost-regex1.90-dev, libboost-serialization1.90.0, libboost-serialization1.90-dev, libboost-stacktrace1.90.0, libboost-stacktrace1.90-dev, libboost-test1.90.0, libboost-test1.90-dev, libboost-thread1.90.0, libboost-thread1.90-dev, libboost-timer1.90.0, libboost-timer1.90-dev, libboost-type-erasure1.90.0, libboost-type-erasure1.90-dev, libboost-wave1.90.0, libboost-wave1.90-dev, libboost-json1.90.0, libboost-json1.90-dev, libboost-url1.90.0, libboost-url1.90-dev, libboost-charconv1.90.0, libboost-charconv1.90-dev, libboost-process1.90.0,
 libboost-process1.90-dev
Architecture: any all
Version: 1.90.0-6.1ubuntu1
Maintainer: Debian Boost Team <team+boost@tracker.debian.org>
Uploaders:  Giovanni Mascellani <gio@debian.org>, Anton Gladky <gladk@debian.org>
Homepage: https://www.boost.org/
Standards-Version: 4.7.4
Vcs-Browser: https://salsa.debian.org/debian/boost
Vcs-Git: https://salsa.debian.org/debian/boost.git
Testsuite: autopkgtest
Testsuite-Triggers: build-essential, clang, cmake, html2text, mpi-default-dev, python3-minimal
Build-Depends: dpkg-dev (>= 1.22.5), debhelper-compat (= 12), dctrl-tools, chrpath, zlib1g-dev, libbz2-dev, liblzma-dev, libzstd-dev, libicu-dev, mpi-default-dev [!i386], bison, flex, docbook-to-man, help2man, xsltproc, doxygen, docbook-xsl, docbook-xml, texlive-latex-base, ghostscript, dh-python, g++, python3, python3-all-dev, python3-numpy [!x32 !i386]
Build-Depends-Indep: graphviz
Build-Conflicts: libopenmpi-dev (= 1.3.2-2)
Package-List:
 libboost-atomic1.90-dev deb libdevel unknown arch=any
 libboost-atomic1.90.0 deb libs unknown arch=any
 libboost-charconv1.90-dev deb libdevel unknown arch=any
 libboost-charconv1.90.0 deb libs unknown arch=any
 libboost-chrono1.90-dev deb libdevel unknown arch=any
 libboost-chrono1.90.0 deb libs unknown arch=any
 libboost-container1.90-dev deb libdevel unknown arch=any
 libboost-container1.90.0 deb libs unknown arch=any
 libboost-context1.90-dev deb libdevel unknown arch=any
 libboost-context1.90.0 deb libs unknown arch=any
 libboost-contract1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-contract1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-coroutine1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-coroutine1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-date-time1.90-dev deb libdevel unknown arch=any
 libboost-date-time1.90.0 deb libs unknown arch=any
 libboost-exception1.90-dev deb libdevel unknown arch=any
 libboost-fiber1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-fiber1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-filesystem1.90-dev deb libdevel unknown arch=any
 libboost-filesystem1.90.0 deb libs unknown arch=any
 libboost-graph-parallel1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-graph-parallel1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-graph1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-graph1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-iostreams1.90-dev deb libdevel unknown arch=any
 libboost-iostreams1.90.0 deb libs unknown arch=any
 libboost-json1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-json1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-locale1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-locale1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-log1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-log1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-math1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-math1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-mpi-python1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-mpi-python1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-mpi1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-mpi1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-nowide1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-nowide1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-numpy1.90-dev deb libdevel unknown arch=alpha,amd64,arm64,armel,armhf,hppa,hurd-amd64,hurd-i386,loong64,m68k,powerpc,ppc64,ppc64el,riscv64,s390x,sh4,sparc64
 libboost-numpy1.90.0 deb libs unknown arch=alpha,amd64,arm64,armel,armhf,hppa,hurd-amd64,hurd-i386,loong64,m68k,powerpc,ppc64,ppc64el,riscv64,s390x,sh4,sparc64
 libboost-process1.90-dev deb libdevel unknown arch=any
 libboost-process1.90.0 deb libs unknown arch=any
 libboost-program-options1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-program-options1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-python1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-python1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-random1.90-dev deb libdevel unknown arch=any
 libboost-random1.90.0 deb libs unknown arch=any
 libboost-regex1.90-dev deb libdevel unknown arch=any
 libboost-regex1.90.0 deb libs unknown arch=any
 libboost-serialization1.90-dev deb libdevel unknown arch=any
 libboost-serialization1.90.0 deb libs unknown arch=any
 libboost-stacktrace1.90-dev deb libdevel unknown arch=any
 libboost-stacktrace1.90.0 deb libs unknown arch=any
 libboost-test1.90-dev deb libdevel unknown arch=any
 libboost-test1.90.0 deb libs unknown arch=any
 libboost-thread1.90-dev deb libdevel unknown arch=any
 libboost-thread1.90.0 deb libs unknown arch=any
 libboost-timer1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-timer1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-type-erasure1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-type-erasure1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-url1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-url1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-wave1.90-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost-wave1.90.0 deb libs unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
 libboost1.90-all-dev deb libdevel unknown arch=any
 libboost1.90-dev deb libdevel unknown arch=any
 libboost1.90-doc deb doc unknown arch=all
 libboost1.90-tools-dev deb libdevel unknown arch=amd64,arm64,armhf,s390x,ppc64el,riscv64
Checksums-Sha1:
 15abccc8e1ea3d105dc25fbe513e4787ef693976 85542004 boost1.90_1.90.0.orig.tar.xz
 0b7a25b3fc930126112650a6aa1574b0fa9843c2 373612 boost1.90_1.90.0-6.1ubuntu1.debian.tar.xz
Checksums-Sha256:
 72e81363dece294942cf4f0ccb86158b390b723d7b332a59a0f869709f306da6 85542004 boost1.90_1.90.0.orig.tar.xz
 0a6445109d731f4c88b474f3df8b0f0f17ffe60d6f9306d951f5773401e2cb96 373612 boost1.90_1.90.0-6.1ubuntu1.debian.tar.xz
Files:
 a9ecc4d1898286e0407be08bcfd138e5 85542004 boost1.90_1.90.0.orig.tar.xz
 f43e164ab031c4e902bd6fede4e8bdac 373612 boost1.90_1.90.0-6.1ubuntu1.debian.tar.xz

-----BEGIN PGP SIGNATURE-----

iQJNBAEBCgA3FiEEkpeKbhleSSGCX3/w808JdE6fXdkFAmqMSsQZHGxvY3V0dXNv
ZmJvcmdAZGViaWFuLm9yZwAKCRDzTwl0Tp9d2feLEACE6aA+pakhv85m2Z8pT7/V
1Vy7y5fO1MiuJySACqBJ8j066YsfKK/rrLmF/mAEJEhLyj/7UmRDNHVbIg8QbEob
xmTmC+6k0bK2KcAI4E+Gip+LW0gXIizE0VbMMfcvtqW3Y/SKl83MXvMOAE6qyhTn
SxOyUFvZh04EZ14eBxNyqKfygFv9VeG1O6gRgL/0LW/vDO9DHVE3JsaFihCYO9Iw
exFNUkU26FSccEgQLQdmMw1Hbtp/UyeLZlHdN8LREYwqy1pBi+ODopYqaPqYLsOy
B6OsM1QU6EZSXAWn8ZXOGYb/PltkMVzJLyDLL4L0YG9HEC3VDp/v6cfYdSrV5Es8
/5i8ayQ5m/tDzjXbRCjoSHOWDbgzAOEYAj4Xyxs+2l+luC/XKxrl0Lr/e1N+JgoT
G0iHj6ULQQqTJOF8Q0wiMLnu4+cpFvsMizwMIJWpGlyYeBNLqVkmRUFGFpVXgM/M
lcji/n39av4QO4b1nAE8uWA16NN60+6kVHH049ITQk6FTqfXeZYWHC1dKInUvICN
tIwsmnc3F3A4DdV3FMRjoHiFq0nwzS9GkCx3P41Ch/NO4xfYGfDRiJTSj1LvMyr3
i1tJFpBhe1G1Kb95L6fY9y3lALVYkgvJ4t44GOWB+jjWVTKzYW0+kLVcmmDxSN6+
fFNAo08S4l/HGb7cPAfOqQ==
=3fbX
-----END PGP SIGNATURE-----
