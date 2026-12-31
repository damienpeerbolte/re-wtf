#ifndef CREACT_VERSION_H
#define CREACT_VERSION_H

#include <stdint.h>

#include "creact/export.h"

#define CREACT_VERSION_MAJOR 1
#define CREACT_VERSION_MINOR 0
#define CREACT_VERSION_PATCH 0

#define CREACT_MAKE_VERSION(major, minor, patch) \
    ((((uint32_t) (major)) << 22) | (((uint32_t) (minor)) << 12) | ((uint32_t) (patch)))

#define CREACT_VERSION CREACT_MAKE_VERSION(CREACT_VERSION_MAJOR, CREACT_VERSION_MINOR, CREACT_VERSION_PATCH)

#ifdef __cplusplus
extern "C" {
#endif

CREACT_API uint32_t creact_version(void);

#ifdef __cplusplus
}
#endif

#endif
