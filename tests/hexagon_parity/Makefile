CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror

all: parity_test skel_host_test

parity_test: parity_test.c ../../hexagon/kernels/ref_kernels.h
	$(CC) $(CFLAGS) -o $@ parity_test.c -lm

# Host build of the DSP implementation + IDL method contract (see skel_host_test.c):
# the counter is a monotonic-ns stand-in here; the device build uses HAP_perf_get_pcycles.
skel_host_test: skel_host_test.c ../../hexagon/skel/s23_impl.c ../../hexagon/skel/s23_iface.h ../../hexagon/skel/s23_idl_api.h ../../hexagon/kernels/s23_fixture.h
	$(CC) $(CFLAGS) -DS23_HOST_TEST -I../../hexagon/skel -o $@ skel_host_test.c ../../hexagon/skel/s23_impl.c -lm

clean:
	rm -f parity_test skel_host_test

.PHONY: clean
