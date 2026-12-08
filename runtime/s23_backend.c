/* s23_backend.c -- backend registry (see s23_backend.h). */
#include "s23_backend.h"

static const s23_backend_info_t g_backends[] = {
  { S23_BACKEND_CPU_REFERENCE,  "cpu_reference",  1, 1 },  /* host oracle     */
  { S23_BACKEND_HEXAGON_SCALAR, "hexagon_scalar", 1, 1 },  /* PR 1-5 evidence */
  { S23_BACKEND_HEXAGON_HVX,    "hexagon_hvx",    0, 0 },  /* skeleton        */
  { S23_BACKEND_HEXAGON_HMX,    "hexagon_hmx",    0, 0 },  /* skeleton        */
};

const s23_backend_info_t *s23_backend_info(s23_backend_kind_t kind) {
  for (unsigned i = 0; i < sizeof g_backends / sizeof g_backends[0]; i++)
    if (g_backends[i].kind == kind) return &g_backends[i];
  return 0;
}

int s23_backend_select(s23_backend_kind_t requested, s23_backend_kind_t *out) {
  const s23_backend_info_t *b = s23_backend_info(requested);
  if (!b || !b->implemented || !b->device_verified || !out) return -1;
  *out = requested;
  return 0;
}
