// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#pragma once

#include "Luau/CodeAllocationData.h"
#include "Luau/CodeGenOptions.h"

#include <map>
#include <vector>

#include <stddef.h>
#include <stdint.h>

namespace Luau
{
namespace CodeGen
{

constexpr uint32_t kCodeAlignment = 32;

struct CodeAllocator
{
    CodeAllocator(size_t blockSize, size_t maxTotalSize);
    CodeAllocator(size_t blockSize, size_t maxTotalSize, AllocationCallback* allocationCallback, void* allocationCallbackContext);
    ~CodeAllocator();

    // Places data and code into the executable page area
    // To allow allocation while previously allocated code is already running, allocation has page granularity
    // It's important to group functions together so that page alignment won't result in a lot of wasted space
    CodeAllocationData allocate(const uint8_t* data, size_t dataSize, const uint8_t* code, size_t codeSize);

    // Marks executable page area as no longer executable and hands its physical pages back to the system
    // Freed allocation area is reused for future allocations
    void deallocate(CodeAllocationData codeAllocationData);

    // Provided to unwind info callbacks
    void* context = nullptr;

    // Called when new block is created to create and setup the unwinding information for all the code in the block
    // 'startOffset' reserves space for data at the beginning of the page
    void* (*createBlockUnwindInfo)(void* context, uint8_t* block, size_t blockSize, size_t& startOffset) = nullptr;

    // Called to destroy unwinding information returned by 'createBlockUnwindInfo'
    void (*destroyBlockUnwindInfo)(void* context, void* unwindData) = nullptr;

    // Rounds 'size' up to the nearest OS page boundary
    static size_t alignToPageSize(size_t size);

private:
    // Unwind information can be placed inside the block with some implementation-specific reservations at the beginning
    // But to simplify block space checks, we limit the max size of all that data
    static const size_t kMaxReservedDataSize = 256;

    bool allocateNewBlock(size_t& unwindInfoSize);

    // Takes a free page range that holds 'size' bytes, leaving the rest of the range free
    // Returns nullptr when no free range is large enough
    uint8_t* takeFreeRange(size_t size);

    // Records [start, start + size) as free, merging it with the free ranges of the same block it touches
    void addFreeRange(uint8_t* start, size_t size);

    // The block holding 'mem', or blocks.size() when no block does
    size_t blockIndexOf(const uint8_t* mem) const;

    uint8_t* allocatePages(size_t size) const;
    void freePages(uint8_t* mem, size_t size) const;

    // Current block we use for allocations
    uint8_t* blockPos = nullptr;
    uint8_t* blockEnd = nullptr;

    // All allocated blocks
    std::vector<uint8_t*> blocks;
    std::vector<void*> unwindInfos;

    // Bytes at the start of each block that hold its unwind information, rounded up to whole pages
    // These pages stay in place for as long as the block exists
    std::vector<size_t> blockHeaderSizes;

    // Page ranges freed by 'deallocate', by start address; each range lies within one block
    std::map<uint8_t*, size_t> freeRanges;

    size_t blockSize = 0;
    size_t maxTotalSize = 0;
    size_t liveAllocations = 0;

    AllocationCallback* allocationCallback = nullptr;
    void* allocationCallbackContext = nullptr;
};

} // namespace CodeGen
} // namespace Luau
