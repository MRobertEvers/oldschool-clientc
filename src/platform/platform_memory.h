#ifndef TORIRS_PLATFORM_MEMORY_H
#define TORIRS_PLATFORM_MEMORY_H

#include <stdbool.h>
#include <stdint.h>

/* Current memory footprint of this client process. */
bool PlatformMemory_FootprintBytes(uint64_t* out_bytes);

/*
 * The size of the heap the C allocator hands this process its blocks from:
 * the wasm heap in a browser (emscripten_get_heap_size), mallinfo's arena
 * and mapped blocks on Linux and Android. False where no honest figure exists
 * without walking the heap -- Windows (HeapWalk visits every block) and
 * macOS (its zone statistics do not move: see the definition) -- and a
 * caller shows its in-use figure with no bar rather than inventing a
 * denominator.
 *
 * A read, not a counter: asked by the Client Settings Status page while it is
 * open and by nothing else.
 */
bool PlatformMemory_HeapBytes(uint64_t* out_bytes);

#endif /* TORIRS_PLATFORM_MEMORY_H */
