#define XXH_INLINE_ALL
#include "xxhash.h"
__declspec(dllexport) unsigned long long h3(const void* p, size_t n) { return XXH3_64bits(p, n); }
