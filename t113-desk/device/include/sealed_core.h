#ifndef DSC_SEALED_CORE_H
#define DSC_SEALED_CORE_H
#include <stddef.h>
#define DSC_CORE_OVERHEAD 100u
/* Opens in place. Only consume bytes [20, size-80) following a successful open. */
int dsc_open_core(unsigned char *image, size_t size, const char *base, const char *version,
                  const unsigned char vendor[32], const unsigned char key[32]);
#endif
