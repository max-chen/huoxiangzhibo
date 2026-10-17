#pragma once
#include <cstddef>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
void *heap_caps_malloc(size_t size, unsigned caps);
void heap_caps_free(void *p);
size_t heap_caps_get_total_size(unsigned caps);
