#ifndef _SHIM_ALLOCA_H
#define _SHIM_ALLOCA_H
#ifndef alloca
#define alloca(size) __builtin_alloca(size)
#endif
#endif
