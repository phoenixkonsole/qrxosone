# 68100EC64 JIT benchmark

`bench.c` holds six freestanding m68k64 kernels of the kinds of code browsers and system programs
spend their time in: a bytecode interpreter (switch dispatch), a hash table, sorting, byte loops
(CRC-32, copy, strlen), calls and structs, floating point. `ec64_bench_host.c` runs them in the
reference interpreter and with the JIT, checks that both give the same results and prints guest MIPS.
`ec64_jit_profile.c` counts the AArch64 instructions on the hot path of every translated block, by
kind, weighted by how often the block ran. That is the measure for the code the JIT writes on a
Pi 4 when there is no Pi 4 to time it on.

```sh
# the m68k64 clang from the prebuilt-toolchains branch (docs/armithlon/prebuilt-toolchains.md)
tests/ec64_bench/build.sh /opt/qrx-os-one/ec64llvm/bin /tmp
# x86-64 host (the lifted code), or natively on AArch64
cc -O2 -Iinclude -Ifull68k -o /tmp/bh tests/ec64_bench/ec64_bench_host.c full68k/qrx68100ec64.c full68k/qrx68100ec64_jit.c -lm -lpthread
/tmp/bh /tmp/bench.elf -n 3                   # -k kernel, -j JIT only, -i interpreter only
# the AArch64 code, here under qemu-aarch64
aarch64-linux-gnu-gcc -O2 -static -Iinclude -Ifull68k -Itests/ec64_bench -o /tmp/prof tests/ec64_bench/ec64_jit_profile.c full68k/qrx68100ec64.c -lm -lpthread
qemu-aarch64 /tmp/prof /tmp/bench.elf          # -k kernel, -d the hottest blocks
QRX_EC64_JIT_VERIFY=1 /tmp/bh /tmp/bench.elf -j   # every block against the interpreter as well
```

Results (2026-12-01, guest MIPS on an x86-64 host, Xeon 2.3 GHz; AArch64 instructions per guest
instruction on the hot path, from the profile under qemu-aarch64):

| kernel | x86-64 before | x86-64 after | AArch64 before | AArch64 after |
| --- | ---: | ---: | ---: | ---: |
| interp | 389 | 1591 | 11.7 | 5.6 |
| hash | 334 | 1573 | 11.7 | 5.1 |
| sort | 462 | 1649 | 10.4 | 4.3 |
| bytes | 367 | 1672 | 13.6 | 6.0 |
| calls | 487 | 1253 | 13.4 | 7.9 |
| float | 221 | 1895 | 14.5 + C calls | 5.0 |
