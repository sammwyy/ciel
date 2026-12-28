#ifndef CIEL_UAPI_TLS_H
#define CIEL_UAPI_TLS_H

#define CIEL_TLS_MODULES 12u
#define CIEL_TLS_TCB_BYTES 128u
#define CIEL_TLS_BASE_WORD(slot) (1u + (slot))
#define CIEL_TLS_SIZE_WORD(slot) (1u + CIEL_TLS_MODULES + (slot))
#define CIEL_TLS_ERRNO_WORD (1u + 2u * CIEL_TLS_MODULES)
#define CIEL_TLS_RUNTIME_WORD (CIEL_TLS_ERRNO_WORD + 1u)

#endif
