/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_CONFIG_H
#define XXEMUL_CONFIG_H

/* Defaults for direct source consumers. CMake generates the variant header. */
#ifndef XXEMUL_ENABLE_X86
#define XXEMUL_ENABLE_X86 1
#endif
#ifndef XXEMUL_ENABLE_ARM
#define XXEMUL_ENABLE_ARM 1
#endif
#ifndef XXEMUL_ENABLE_MIPS
#define XXEMUL_ENABLE_MIPS 1
#endif
#ifndef XXEMUL_ENABLE_M68K
#define XXEMUL_ENABLE_M68K 1
#endif
#ifndef XXEMUL_ENABLE_PPC
#define XXEMUL_ENABLE_PPC 1
#endif
#ifndef XXEMUL_ENABLE_SPU
#define XXEMUL_ENABLE_SPU 1
#endif
#ifndef XXEMUL_ENABLE_RISCV
#define XXEMUL_ENABLE_RISCV 1
#endif
#ifndef XXEMUL_ENABLE_SPARC
#define XXEMUL_ENABLE_SPARC 0
#endif
#ifndef XXEMUL_ENABLE_MOS65XX
#define XXEMUL_ENABLE_MOS65XX 1
#endif
#ifndef XXEMUL_ENABLE_Z80
#define XXEMUL_ENABLE_Z80 1
#endif
#ifndef XXEMUL_ENABLE_M680X
#define XXEMUL_ENABLE_M680X 1
#endif
#ifndef XXEMUL_ENABLE_MSDOS
#define XXEMUL_ENABLE_MSDOS 1
#endif
#ifndef XXEMUL_ENABLE_WINDOWS
#define XXEMUL_ENABLE_WINDOWS 1
#endif
#ifndef XXEMUL_ENABLE_ELF
#define XXEMUL_ENABLE_ELF 1
#endif
#ifndef XXEMUL_ENABLE_DARWIN
#define XXEMUL_ENABLE_DARWIN 1
#endif
#ifndef XXEMUL_ENABLE_ATARIST
#define XXEMUL_ENABLE_ATARIST 0
#endif
#ifndef XXEMUL_ENABLE_AMIGAOS
#define XXEMUL_ENABLE_AMIGAOS 1
#endif
#ifndef XXEMUL_ENABLE_OS2
#define XXEMUL_ENABLE_OS2 0
#endif
#ifndef XXEMUL_ENABLE_WIN16
#define XXEMUL_ENABLE_WIN16 0
#endif
#ifndef XXEMUL_ENABLE_DEX
#define XXEMUL_ENABLE_DEX 0
#endif
#ifndef XXEMUL_ENABLE_DOTNET
#define XXEMUL_ENABLE_DOTNET 0
#endif

#endif
