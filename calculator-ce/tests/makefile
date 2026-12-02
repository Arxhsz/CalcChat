# Host tests for the CE app's portable modules (framing, payload, wrap,
# link engine, demo responder). Requires a host C compiler.
CC ?= cc
SRC = ../src
CFLAGS = -std=c11 -Wall -Wextra -g -fsanitize=address,undefined \
         -DCC_HOST_TEST -Istubs -I../../shared -I$(SRC)

host_test: host_test.c ../../shared/frame.c ../../shared/payload.c $(SRC)/wrap.c \
           $(SRC)/demo.c $(SRC)/link.c
	$(CC) $(CFLAGS) -o $@ $^

test: host_test
	./host_test

clean:
	rm -rf host_test host_test.dSYM

.PHONY: test clean
