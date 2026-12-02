# CalcChat for the TI-84 Plus SE / Silver Edition: one-page Flash app.
#   make            -> bin/CALCHAT.8xk (signed with the public freeware key 0104)
# Needs SDCC (z80) and rabbitsign (see README).
SDCC   ?= sdcc
SDAS   ?= sdasz80
RABBIT ?= $(HOME)/.local/bin/rabbitsign

# Code after the header + start-up (crt0.s); globals in tempSwapArea (323 B).
CFLAGS  = -mz80 --reserve-regs-iy --opt-code-size --max-allocs-per-node 200000 \
          -I../shared -Isrc -I../calculator-ce/src --std-c11
LDFLAGS = -mz80 --no-std-crt0 --code-loc 0x40C0 --data-loc 0x82A5

SRCS = src/main.c src/os.c src/tilink.c src/lcd.c src/font.c src/link.c \
       src/ui.c src/screens.c ../calculator-ce/src/wrap.c \
       ../shared/frame.c ../shared/payload.c
OBJS = $(patsubst %.c,obj/%.rel,$(notdir $(SRCS)))

vpath %.c src ../calculator-ce/src ../shared

all: bin/CALCHAT.8xk

obj bin:
	mkdir -p $@

obj/crt0.rel: src/crt0.s | obj
	$(SDAS) -plosgff -o $@ $<

obj/%.rel: %.c src/*.h ../shared/*.h | obj
	$(SDCC) $(CFLAGS) -c -o $@ $<

obj/CALCHAT.ihx: obj/crt0.rel $(OBJS)
	$(SDCC) $(LDFLAGS) -o $@ obj/crt0.rel $(OBJS)
	@awk '/^_DATA|^_INITIALIZED|^_CODE/ {print "  area " $$0}' obj/CALCHAT.map | head -5

bin/CALCHAT.8xk: obj/CALCHAT.ihx tools/ihx2bin.py | bin
	python3 tools/ihx2bin.py $< obj/CALCHAT.bin
	$(RABBIT) -b -g -p -o $@ obj/CALCHAT.bin
	@ls -l $@

src/font.c: tools/mkfont.py
	python3 tools/mkfont.py

clean:
	rm -rf obj bin

.PHONY: all clean
