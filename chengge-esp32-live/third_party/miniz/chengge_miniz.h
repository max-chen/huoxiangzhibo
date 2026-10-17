#pragma once
// Project adapter: ESP32-S3 ROM exports incompatible tinfl_* symbols.
// Prefix every inflater entry point and initialize identical C/C++ ABI macros.
#define tinfl_decompress chengge_tinfl_decompress
#define tinfl_decompress_mem_to_heap chengge_tinfl_decompress_mem_to_heap
#define tinfl_decompress_mem_to_mem chengge_tinfl_decompress_mem_to_mem
#define tinfl_decompress_mem_to_callback chengge_tinfl_decompress_mem_to_callback
#define tinfl_decompressor_alloc chengge_tinfl_decompressor_alloc
#define tinfl_decompressor_free chengge_tinfl_decompressor_free
#include "miniz.h"
