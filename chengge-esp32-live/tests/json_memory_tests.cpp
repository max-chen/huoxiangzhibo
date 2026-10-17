#include "json_memory.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
static cJSON_Hooks captured{};
static size_t total = 8 * 1024 * 1024;
static unsigned allocation_caps = 0;
static unsigned initialized = 0, freed = 0;
static bool fail_allocation = false;
void cJSON_InitHooks(cJSON_Hooks *hooks) { captured = *hooks; ++initialized; }
void *heap_caps_malloc(size_t n, unsigned caps) {
  allocation_caps = caps;
  return fail_allocation ? nullptr : std::malloc(n);
}
void heap_caps_free(void *p) { ++freed; std::free(p); }
size_t heap_caps_get_total_size(unsigned caps) { assert(caps == MALLOC_CAP_SPIRAM); return total; }
int main() {
  init_json_memory();
  assert(initialized == 1 && captured.malloc_fn && captured.free_fn);
  for (size_t n : {size_t(1),size_t(16),size_t(32),size_t(64),size_t(100000)}) {
    void *p = captured.malloc_fn(n);
    assert(p && allocation_caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    captured.free_fn(p);
  }
  assert(freed == 5);
  fail_allocation = true;
  assert(captured.malloc_fn(16) == nullptr); // no fallback that consumes the RTOS pool
  total = 0;
  init_json_memory();
  assert(initialized == 1); // unsupported/no-PSRAM board retains the default allocator
  std::puts("JSON memory hook regression passed: short/large allocations, matching free, no internal fallback.");
}
