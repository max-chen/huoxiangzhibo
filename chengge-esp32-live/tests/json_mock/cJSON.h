#pragma once
#include <cstddef>
struct cJSON_Hooks { void *(*malloc_fn)(size_t); void (*free_fn)(void *); };
void cJSON_InitHooks(cJSON_Hooks *hooks);
