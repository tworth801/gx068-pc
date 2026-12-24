/* Saved games hold a copy of Musashi's CPU struct. Its tail is pointers into this program (cycle tables and
   callbacks), which are only valid in the run that wrote them, so everything before the pointers is restored. */
#include <stddef.h>
#include <string.h>
#include "m68kcpu.h"
void ax_cpu_restore(const void *src) { memcpy(&m68ki_cpu, src, offsetof(m68ki_cpu_core, cyc_instruction)); }
