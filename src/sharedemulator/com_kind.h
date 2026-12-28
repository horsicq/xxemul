/* SPDX-License-Identifier: MIT */
#ifndef CX_COM_KIND_H
#define CX_COM_KIND_H

#include <stddef.h>
#include <stdint.h>

/* What following the code of a raw .COM file from its entry at 100h finds. */
typedef struct com_walk {
    unsigned steps; /* instructions */
    unsigned calls; /* calls of the operating system */
    unsigned bad;   /* undefined instructions and jumps out of the program */
} com_walk;

void com_walk_cpm(const uint8_t *image, size_t size, com_walk *walk); /* as 8080 and Z80 code */
void com_walk_dos(const uint8_t *image, size_t size, com_walk *walk); /* as 16-bit x86 code */

/* CP/M and DOS programs have the same extension and no header. Returns 1 for a
 * CP/M program, 0 for a DOS one and when nothing tells them apart. */
int com_is_cpm(const uint8_t *image, size_t size);

#endif
