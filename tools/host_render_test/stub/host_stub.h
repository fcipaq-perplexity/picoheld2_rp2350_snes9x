#pragma once
#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
static inline void* sfe_mem_malloc(size_t n) { return malloc(n); }
static inline void* sfe_mem_calloc(size_t a, size_t b) { return calloc(a, b); }
static inline void sfe_mem_free(void* p) { free(p); }
