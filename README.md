# xxemul

The shared guest device API is in `xxemul/xxemul_devices.h`. A frontend can
publish text, indexed VGA, or packed-pixel frames and send keyboard and
pointer events through a per-session queue. The DOS adapter feeds BIOS
keyboard services and the DOS mouse interrupt. The Windows adapter presents
the selected guest window's GDI bitmap and delivers input to its message
queue. Video publication and input delivery run between guest steps.

`xxemul/xxemul_audio.h` provides a per-machine PCM stream and a WAV writer.
A DOS machine mixes the PC speaker, AdLib/OPL FM and Sound Blaster 8-bit PCM.
The DOS speaker produces mono signed 16-bit samples at 48 kHz when enabled.

A C11 instruction emulator for the nine native families in `cdisasm`, with
optional Dalvik and .NET CIL support. The flat-memory API accepts individual
CPU profiles for x86, ARM, MIPS, M68K, PowerPC, Cell SPU, MOS65XX, Z80 and
M680X. It also models parts of DOS, Windows, Linux, FreeBSD, NetBSD, OpenBSD, macOS, AmigaOS, Atari ST and OS/2
for supported executable formats.

Build with CMake and sibling checkouts of `xxfclib`, `cdisasm`, and `xxbyte`
(for bytecode support). Link `xxemul::xxemul`. See the
[public headers](include/xxemul/) for supported formats and limitations.

```sh
cmake -S . -B build
cmake --build build --config Release
```

Choose native CPU families with `XXEMUL_ARCHITECTURES` and guest systems with
`XXEMUL_PLATFORMS`. Both accept `all` or a comma-separated list. CPU choices
are `x86`, `arm`, `mips`, `m68k`, `ppc`, `spu`, `mos65xx`, `z80` and `m680x`.
Platform choices are `msdos`, `windows`, `elf` (Linux, FreeBSD, NetBSD and OpenBSD), `darwin`
(Mach-O), `amigaos`, `atarist`, and `os2` (32-bit x86 LX). The default `all` selects the guest systems supported
by the chosen CPUs. Use `none` for flat-memory execution only.

For x86 with DOS COM and MZ loading, configure a separate build directory.
Add `-DXXEMUL_BUILD_VIEWER=ON` to include the optional DOS display viewer.

```sh
cmake -S . -B build-dos -DXXEMUL_ARCHITECTURES=x86 -DXXEMUL_PLATFORMS=msdos
cmake --build build-dos
ctest --test-dir build-dos --output-on-failure
```

CP/M 2.2 support is available through the optional `xxemul_cpm` library.
Set `XXEMUL_ENABLE_CPM=ON` with the Z80 architecture enabled and link
`xxemul::cpm`. The library uses C++17 internally and exposes a C API in
`<xxemul/xxemul_cpm.h>`. It loads CP/M COM programs for the Z80 or 8080,
handles console I/O, and maps drive A to a host working directory. Embedded
CMake builds should enable C and C++ in the parent project before adding
the component.

`XXEMUL_ENABLE_DEX=AUTO` includes Dalvik in full builds and omits it in
reduced builds. Set `XXEMUL_ENABLE_DEX=ON` or `OFF` to keep that choice
when switching profiles. CIL is available with `XXEMUL_ENABLE_DOTNET=ON`. The generated and
installed `<xxemul/xxemul_config.h>` publishes each selected architecture,
platform and interpreter as a numeric `XXEMUL_ENABLE_*` macro. For example,
`#if XXEMUL_ENABLE_X86 && XXEMUL_ENABLE_MSDOS` tests for DOS on x86.

With `XXEMUL_ENABLE_DOTNET=ON`, use `xxemul_dotnet_create_file` to load
a managed PE and `xxemul_dotnet_entry_point` or `xxemul_dotnet_find_method`
to select a static method. The debugging interface in
`<xxemul/xxemul_dotnet_runtime.h>` accepts a method with no parameters
or a single `System.String[]`. Pass the program arguments without the
executable name. The session owns a private VM and worker thread. Keep
the program alive until `xxemul_dotnet_debug_destroy` and use one
controller thread per session.

`xxemul_dotnet_debug_start` pauses before the first instruction, including
a module or class initializer if one runs. `xxemul_dotnet_debug_step`
enters calls and follows exception transfers. Read live frames by depth
and inspect arguments, locals and evaluation stack entries by index.
Index zero on the evaluation stack denotes the bottom. Writes require a
numeric value with the existing kind in the innermost frame. Managed
pointers are displayed by kind only. The interpreter supports indirect
loads and stores on compatible live argument and local slots. The session
uses the built-in interpreter without external runtime or P/Invoke callbacks.

For Dalvik stepping, load a DEX or APK with `xxemul_dex_create_file` and
select a method with `xxemul_dex_find_method`. The API in
`<xxemul/xxemul_dex_runtime.h>` runs one invocation per debug session.
`xxemul_dex_debug_start` copies the argument words and stops before the
first instruction, which may be in a class initializer. A worker thread
preserves the VM and its nested calls between steps. Use one controller
thread per session and keep the program alive until after
`xxemul_dex_debug_destroy`, which also cancels a paused invocation.

Inspect frames with `xxemul_dex_debug_frame_at` before each step. Depth
zero is editable through `xxemul_dex_debug_set_register`. Register words
are 32 bits and the register array is valid until the next step or destroy.
Add the frame PC to `xxemul_dex_code_offset` to locate the instruction in
the method's DEX member. `xxemul_dex_debug_step` reports `XXEMUL_STATUS_OK`
at each pause and `XXEMUL_STATUS_HALTED` on normal return. Read the result
or diagnostic with `xxemul_dex_debug_result`. APK support here covers
Dalvik methods in the archive. Android framework services and activity
startup are outside the scope of this API.

Pass a public `CDISASM_*_CPU_*` ID (or an x86 `CDISASM_CPU_*` ID) to
`xxemul_create_cpu(&config, cpu_id, &status)`. Zero-initializing `config.arch`
and `config.mode` selects the family and default mode for that profile.
The CLI accepts the numeric ID as `cpu=0x...`. It also accepts catalog names
for M68K, PowerPC, SPU, MOS65XX, Z80 and M680X. For example, this Z80
program loads 42 into A and halts.

```sh
build/xxemul_cli z80 0x1000 3e 2a 76
```

Every CPU profile enables its available undocumented opcodes by default.
Call `xxemul_set_undocumented_opcodes(emulator, 0)` to disable them for
formatting and execution, or pass `1` to enable them again.
On the CLI, pass `--no-undocumented` or `--undocumented` before the CPU
name or image command (`--image`, `--run`, or `--dos`). Both settings work
across all profiles and affect instructions the decoder marks as undocumented.
See the [execution coverage](docs/DETAILS.md#native-cpu-profiles).

License: [MIT](LICENSE).
