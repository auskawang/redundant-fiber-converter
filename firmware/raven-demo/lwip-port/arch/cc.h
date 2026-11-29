#ifndef RAVEN_LWIP_CC_H
#define RAVEN_LWIP_CC_H
#include <stdint.h>
uint32_t raven_lwip_rand(void);
void raven_lwip_assert(void);
#define LWIP_PLATFORM_DIAG(message) do { } while (0)
#define LWIP_PLATFORM_ASSERT(message) raven_lwip_assert()
#endif
