/* s23_kernel_select.c -- kernel availability registry (brief PR 7.1).
 *
 * `verified` flips to 1 ONLY when the kernel has passed its device parity run and
 * microbench with raw evidence recorded under measurements/evidence/ (see
 * DEVICE_READINESS.md). Until then HVX/HMX stay unavailable and any request for
 * them fails with S23_ERR_KERNEL -- never a silent scalar fallback.
 */
#include "s23_kernel_select.h"
#include "../skel/s23_iface.h"

typedef struct {
  uint32_t kind;
  const char *name;
  int implemented;  /* kernel body exists (not just an interface)                 */
  int verified;     /* device evidence recorded -- the only switch that enables it */
} s23_kernel_reg_t;

static const s23_kernel_reg_t s23_kernels[] = {
  { S23_KERNEL_SCALAR, "scalar", 1, 1 },  /* correctness reference: always on     */
  { S23_KERNEL_HVX,    "hvx",    0, 0 },  /* skeleton: no body, no device evidence*/
  { S23_KERNEL_HMX,    "hmx",    0, 0 },  /* skeleton: no body, no device evidence*/
};

static const s23_kernel_reg_t *s23_kernel_reg(uint32_t kind) {
  for (unsigned i = 0; i < sizeof(s23_kernels) / sizeof(s23_kernels[0]); i++)
    if (s23_kernels[i].kind == kind) return &s23_kernels[i];
  return 0;
}

int s23_kernel_available(uint32_t kind) {
  const s23_kernel_reg_t *r = s23_kernel_reg(kind);
  return r && r->implemented && r->verified;
}

const char *s23_kernel_name(uint32_t kind) {
  const s23_kernel_reg_t *r = s23_kernel_reg(kind);
  return r ? r->name : "unknown";
}

int s23_kernel_resolve(uint32_t requested, uint32_t *resolved) {
  if (!resolved) return S23_ERR_KERNEL;
  if (!s23_kernel_available(requested)) return S23_ERR_KERNEL;
  *resolved = requested;   /* no substitution path exists */
  return S23_OK;
}
