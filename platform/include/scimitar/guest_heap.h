#pragma once
// The guest's malloc heap: blocks in guest memory [kHeapBase, kHeapBase +
// kHeapSize), committed as the heap grows. Thread-safe. Every block is 16-byte
// aligned and preceded by a 16-byte header holding its size.
#include <cstdint>

#include "scimitar/guest_memory.h"

namespace scimitar::heap {

constexpr uint32_t kHeapBase = 0x80000000, kHeapSize = 0x60000000;

uint32_t alloc(GuestMemory& m, uint32_t size, uint32_t align = 16);  // 0 when exhausted
void release(GuestMemory& m, uint32_t p);  // ignores 0 and pointers outside the heap
uint32_t size_of(GuestMemory& m, uint32_t p);  // usable size of a live block
bool contains(uint32_t p);

// Bytes in live blocks (headers included), bytes ever carved from the heap
// (the high-water mark; freed blocks are reused, not returned), and the size.
struct Usage {
    uint64_t in_use, carved, size;
};
Usage usage();

}  // namespace scimitar::heap
