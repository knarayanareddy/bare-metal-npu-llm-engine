CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror

all: parity_test skel_host_test kernel_contract_test

parity_test: parity_test.c ../../hexagon/kernels/ref_kernels.h
	$(CC) $(CFLAGS) -o $@ parity_test.c -lm

# Host build of the DSP implementation + IDL method contract (see skel_host_test.c):
# the counter is a monotonic-ns stand-in here; the device build uses HAP_perf_get_pcycles.
skel_host_test: skel_host_test.c ../../hexagon/skel/s23_impl.c ../../hexagon/skel/s23_iface.h ../../hexagon/skel/s23_idl_api.h ../../hexagon/kernels/s23_fixture.h ../../hexagon/kernels/s23_kernel_select.c
	$(CC) $(CFLAGS) -DS23_HOST_TEST -I../../hexagon/skel -o $@ skel_host_test.c ../../hexagon/skel/s23_impl.c ../../hexagon/kernels/s23_kernel_select.c -lm

# Brief PR 7 gates: kernel selector semantics, HVX/HMX interface gates (explicit
# not-implemented, no silent fallback), dequant contract lock, GDN full parity.
kernel_contract_test: kernel_contract_test.c ../../hexagon/kernels/ref_kernels.h ../../hexagon/kernels/s23_kernel_select.c ../../hexagon/kernels/s23_dequant_hvx.c ../../hexagon/kernels/s23_gemm_hmx.c
	$(CC) $(CFLAGS) -I../../hexagon/skel -I../../hexagon/kernels -o $@ kernel_contract_test.c ../../hexagon/kernels/s23_kernel_select.c ../../hexagon/kernels/s23_dequant_hvx.c ../../hexagon/kernels/s23_gemm_hmx.c -lm

clean:
	rm -f parity_test skel_host_test kernel_contract_test

.PHONY: clean
