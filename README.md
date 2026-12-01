# xxemul

A C11 instruction emulator for the nine native families in `cdisasm`, with
optional Dalvik and .NET CIL support. The flat-memory API accepts individual
CPU profiles for x86, ARM, MIPS, M68K, PowerPC, Cell SPU, MOS65XX, Z80 and
M680X. It also models parts of DOS, Windows, Linux, FreeBSD, macOS and AmigaOS
for supported executable formats.

Build with CMake and sibling checkouts of `xxfclib`, `cdisasm`, and `xxbyte`
(for bytecode support). Link `xxemul::xxemul`. See the
[public headers](include/xxemul/) for supported formats and limitations.

```sh
cmake -S . -B build
cmake --build build --config Release
```

Pass a public `CDISASM_*_CPU_*` ID (or an x86 `CDISASM_CPU_*` ID) to
`xxemul_create_cpu(&config, cpu_id, &status)`. Zero-initializing `config.arch`
and `config.mode` selects the family and default mode for that profile.
The CLI accepts the numeric ID as `cpu=0x...`. It also accepts catalog names
for M68K, PowerPC, SPU, MOS65XX, Z80 and M680X. For example, this Z80
program loads 42 into A and halts.

```sh
build/xxemul_cli z80 0x1000 3e 2a 76
```

Use `xxemul_set_undocumented_opcodes(emulator, enabled)` for x86, the
NMOS 6502 and the original Z80. New 6502 and Z80 instances start with the
option off. The legacy undocumented profiles enable it initially, as do
x86 profiles that advertise the option. Instruction coverage varies by
profile. See the [execution coverage](docs/DETAILS.md#native-cpu-profiles).

License: [MIT](LICENSE).
