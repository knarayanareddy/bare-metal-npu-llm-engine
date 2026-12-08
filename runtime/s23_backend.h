/* s23_backend.h -- backend interface (brief PR 8.2.5).
 *
 * The four named backends and their explicit capability/selection result. The
 * kernel-level selection (PR 7) lives in hexagon/kernels/s23_kernel_select.h;
 * this interface adds the runtime-facing identity each request/response and the
 * UI must record. NO backend ever silently substitutes for another (the PR 7
 * rule), so "what ran" is always what was selected or the call failed.
 */
#ifndef S23_BACKEND_H
#define S23_BACKEND_H

#include <stdint.h>
#include "../hexagon/kernels/s23_kernel_select.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  S23_BACKEND_CPU_REFERENCE = 0,   /* host float reference (tests/oracle)     */
  S23_BACKEND_HEXAGON_SCALAR = 1,  /* DSP scalar (correctness reference)      */
  S23_BACKEND_HEXAGON_HVX = 2,
  S23_BACKEND_HEXAGON_HMX = 3,
} s23_backend_kind_t;

typedef struct {
  s23_backend_kind_t kind;
  const char *name;        /* "cpu_reference" | "hexagon_scalar" | ...        */
  int implemented;         /* code exists                                     */
  int device_verified;     /* device evidence recorded (DEVICE_READINESS.md)  */
} s23_backend_info_t;

/* Capability query; returns NULL for unknown kinds. */
const s23_backend_info_t *s23_backend_info(s23_backend_kind_t kind);

/* Select a backend. Returns 0 + *out = the EXACT selection, or -1 if the
 * backend is not usable (not implemented / no device evidence when required).
 * There is no fallback: callers must surface the failure. */
int s23_backend_select(s23_backend_kind_t requested, s23_backend_kind_t *out);

#ifdef __cplusplus
}
#endif
#endif /* S23_BACKEND_H */
