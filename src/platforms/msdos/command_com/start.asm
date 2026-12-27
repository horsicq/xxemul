; Start-up code and DOS glue of the built-in COMMAND.COM (tiny model, no C library).
        .8086
DGROUP  group _TEXT,CONST,CONST2,_DATA,_BSS,STACK
_TEXT   segment word public 'CODE'
        assume cs:DGROUP,ds:DGROUP
        extrn main_:near
        public start_, int21_, exec_, int10_
        org 100h
start_: cld
        mov     di, offset DGROUP:bss_start     ; clear _BSS and the stack
        mov     cx, offset DGROUP:stack_end
        sub     cx, di
        cli
        mov     sp, offset DGROUP:stack_end
        sti
        xor     ax, ax
        rep     stosb
        mov     bx, offset DGROUP:stack_end+15  ; keep only our own memory
        mov     cl, 4
        shr     bx, cl
        mov     ah, 4ah
        int     21h
        mov     dx, offset DGROUP:on_break
        mov     ax, 2523h
        int     21h
        call    main_
        mov     ah, 4ch                         ; AL = result of main
        int     21h

on_break:
        mov     byte ptr cs:_broken, 1
        iret

; void int21(void): INT 21h with the registers in _R (ax bx cx dx si di ds es carry)
int21_: push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    ds
        push    es
        mov     ax, _R
        mov     bx, _R+2
        mov     cx, _R+4
        mov     dx, _R+6
        mov     si, _R+8
        mov     di, _R+10
        mov     es, _R+14
        mov     ds, _R+12
        int     21h
        pushf
        push    ds
        push    cs
        pop     ds
        mov     _R, ax
        pop     _R+12
        mov     _R+2, bx
        mov     _R+4, cx
        mov     _R+6, dx
        mov     _R+8, si
        mov     _R+10, di
        mov     _R+14, es
        pop     ax
        and     ax, 1
        mov     _R+16, ax
        pop     es
        pop     ds
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        mov     ax, _R
        ret

; void int10(void): INT 10h with the same block
int10_: push    bx
        push    cx
        push    dx
        push    bp
        mov     ax, _R
        mov     bx, _R+2
        mov     cx, _R+4
        mov     dx, _R+6
        int     10h
        mov     _R, ax
        mov     _R+2, bx
        mov     _R+6, dx
        pop     bp
        pop     dx
        pop     cx
        pop     bx
        ret

; EXEC: name in _R+6, parameter block in _R+2; carry in _R+16.
; DOS 2 destroys every register, so SS:SP is kept in the code segment.
exec_:  push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    bp
        push    es
        mov     cs:save_sp, sp
        push    ds
        pop     es
        mov     dx, _R+6
        mov     bx, _R+2
        mov     ax, 4b00h
        int     21h
        cli
        mov     bx, cs
        mov     ss, bx
        mov     sp, cs:save_sp
        sti
        mov     ds, bx
        cld
        mov     _R, ax
        sbb     ax, ax
        and     ax, 1
        mov     _R+16, ax
        pop     es
        pop     bp
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret
save_sp dw      0
_TEXT   ends
CONST   segment word public 'DATA'
CONST   ends
CONST2  segment word public 'DATA'
CONST2  ends
_DATA   segment word public 'DATA'
        extrn   _R:word
        extrn   _broken:byte
_DATA   ends
_BSS    segment word public 'BSS'
bss_start label byte
_BSS    ends
STACK   segment para stack 'STACK'
        db      5120 dup (?)
stack_end label byte
STACK   ends
        end     start_
