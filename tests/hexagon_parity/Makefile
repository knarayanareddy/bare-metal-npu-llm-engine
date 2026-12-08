CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror

all: parity_test

parity_test: parity_test.c ../../hexagon/kernels/ref_kernels.h
	$(CC) $(CFLAGS) -o $@ parity_test.c -lm

clean:
	rm -f parity_test

.PHONY: clean
