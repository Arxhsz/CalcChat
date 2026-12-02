;; CalcChat for the TI-84 Plus SE: Flash application start-up.
;; The OS maps the app's page at 4000h and runs the code that follows the
;; header. The header is signed by rabbitsign (tools/build.sh), which also
;; fills in the length and page-count fields.
        .module crt0
        .globl  _main
        .globl  l__DATA, s__DATA
        .globl  l__INITIALIZER, s__INITIALIZER, s__INITIALIZED

        .area   _HEADER (ABS)
        .org    0x4000
        .db     0x80, 0x0F, 0x00, 0x00, 0x00, 0x00   ; program length (filled by rabbitsign)
        .db     0x80, 0x12, 0x01, 0x04               ; key 0104 (freeware)
        .db     0x80, 0x21, 0x01                     ; app id
        .db     0x80, 0x31, 0x01                     ; build
        .db     0x80, 0x48                           ; name, 8 chars
        .ascii  "CALCHAT "
        .db     0x80, 0x81, 0x01                     ; pages (fixed by rabbitsign -p)
        .db     0x80, 0x90                           ; no default splash screen
        .db     0x03, 0x26, 0x09, 0x04, 0x00, 0x00, 0x00, 0x00   ; date stamp
        .db     0x02, 0x0D, 0x40                     ; date stamp signature (64 bytes)
        .ds     64
        .db     0x80, 0x7F, 0x00, 0x00, 0x00, 0x00   ; program image (must be last)
        ;; Code starts after this field; pad with NOPs so 4080h is safe too.
        .ds     16

        .org    0x4080
start:
        ;; Zero our RAM globals (_DATA lives in tempSwapArea, see makefile).
        ld      bc, #l__DATA
        ld      a, b
        or      a, c
        jr      z, 1$
        ld      hl, #s__DATA
        ld      (hl), #0
        dec     bc
        ld      a, b
        or      a, c
        jr      z, 1$
        ld      d, h
        ld      e, l
        inc     de
        ldir
1$:
        ;; Copy initialised globals (normally none).
        ld      bc, #l__INITIALIZER
        ld      a, b
        or      a, c
        jr      z, 2$
        ld      de, #s__INITIALIZED
        ld      hl, #s__INITIALIZER
        ldir
2$:
        call    _main
        ;; Back to the home screen: B_JUMP(_JForceCmdNoChar).
        call    0x0050
        .dw     0x4027

        ;; Area order for the linker.
        .area   _HOME
        .area   _CODE
        .area   _INITIALIZER
        .area   _GSINIT
        .area   _GSFINAL
        .area   _DATA
        .area   _INITIALIZED
        .area   _BSEG
        .area   _BSS
        .area   _HEAP
