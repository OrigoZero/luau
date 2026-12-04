// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#include "Luau/CodeAllocator.h"

#include "Luau/CodeGenCommon.h"

#include <iterator>

#include <string.h>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

const size_t kPageSize = 4096;
#else
#include <sys/mman.h>
#include <unistd.h>

#if defined(__FreeBSD__) && !(_POSIX_C_SOURCE >= 200112L)
const size_t kPageSize = getpagesize();
#else
const size_t kPageSize = sysconf(_SC_PAGESIZE);
#endif
#endif

#ifdef __APPLE__
extern "C" void sys_icache_invalidate(void* start, size_t len);
#endif


#if defined(_WIN32)
static uint8_t* allocatePagesImpl(size_t size)
{
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return (uint8_t*)VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

static void freePagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    if (VirtualFree(mem, 0, MEM_RELEASE) == 0)
        CODEGEN_ASSERT(!"failed to deallocate block memory");
}

[[nodiscard]] static bool makePagesExecutable(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    DWORD oldProtect;
    return VirtualProtect(mem, size, PAGE_EXECUTE_READ, &oldProtect) != 0;
}

[[nodiscard]] static bool makePagesNotExecutable(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    DWORD oldProtect;
    return VirtualProtect(mem, size, PAGE_READWRITE, &oldProtect) != 0;
}

[[nodiscard]] static bool makePagesReadOnly(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    DWORD oldProtect;
    return VirtualProtect(mem, size, PAGE_READONLY, &oldProtect) != 0;
}

// Hands the physical pages of a freed range back to the system; the range stays reserved
static void releasePagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    if (VirtualFree(mem, size, MEM_DECOMMIT) == 0)
        CODEGEN_ASSERT(!"Failed to decommit freed code pages");
}

// Commits a released range again, readable and writable, before it holds a new allocation
[[nodiscard]] static bool reclaimPagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return VirtualAlloc(mem, size, MEM_COMMIT, PAGE_READWRITE) == mem;
}

static void flushInstructionCache(uint8_t* mem, size_t size)
{
#if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_APP | WINAPI_PARTITION_SYSTEM)
    if (FlushInstructionCache(GetCurrentProcess(), mem, size) == 0)
        CODEGEN_ASSERT(!"Failed to flush instruction cache");
#endif
}
#else
static uint8_t* allocatePagesImpl(size_t size)
{
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

#ifdef __APPLE__
    void* result = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
#else
    void* result = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
#endif

    return (result == MAP_FAILED) ? nullptr : static_cast<uint8_t*>(result);
}

static void freePagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    if (munmap(mem, size) != 0)
        CODEGEN_ASSERT(!"Failed to deallocate block memory");
}

[[nodiscard]] static bool makePagesExecutable(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return mprotect(mem, size, PROT_READ | PROT_EXEC) == 0;
}

[[nodiscard]] static bool makePagesNotExecutable(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return mprotect(mem, size, PROT_READ | PROT_WRITE) == 0;
}

[[nodiscard]] static bool makePagesReadOnly(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return mprotect(mem, size, PROT_READ) == 0;
}

// Hands the physical pages of a freed range back to the system; the range stays mapped readable and writable
static void releasePagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

#ifdef __APPLE__
    int advice = MADV_FREE;
#else
    int advice = MADV_DONTNEED;
#endif

    if (madvise(mem, size, advice) != 0)
        CODEGEN_ASSERT(!"Failed to release freed code pages");
}

// A released range is mapped readable and writable, and the system supplies its pages again as they are written
[[nodiscard]] static bool reclaimPagesImpl(uint8_t* mem, size_t size)
{
    CODEGEN_ASSERT((uintptr_t(mem) & (kPageSize - 1)) == 0);
    CODEGEN_ASSERT(size == Luau::CodeGen::CodeAllocator::alignToPageSize(size));

    return true;
}

static void flushInstructionCache(uint8_t* mem, size_t size)
{
#ifdef __EMSCRIPTEN__
#elif defined(__APPLE__)
    sys_icache_invalidate(mem, size);
#else
    __builtin___clear_cache((char*)mem, (char*)mem + size);
#endif
}
#endif

namespace Luau
{
namespace CodeGen
{

size_t CodeAllocator::alignToPageSize(size_t size)
{
    return (size + kPageSize - 1) & ~(kPageSize - 1);
}

CodeAllocator::CodeAllocator(size_t blockSize, size_t maxTotalSize)
    : CodeAllocator(blockSize, maxTotalSize, nullptr, nullptr)
{
}

CodeAllocator::CodeAllocator(size_t blockSize, size_t maxTotalSize, AllocationCallback* allocationCallback, void* allocationCallbackContext)
    : blockSize{blockSize}
    , maxTotalSize{maxTotalSize}
    , allocationCallback{allocationCallback}
    , allocationCallbackContext{allocationCallbackContext}
{
    CODEGEN_ASSERT(blockSize > kMaxReservedDataSize);
    CODEGEN_ASSERT(maxTotalSize >= blockSize);
}

CodeAllocator::~CodeAllocator()
{
    if (destroyBlockUnwindInfo)
    {
        for (void* unwindInfo : unwindInfos)
            destroyBlockUnwindInfo(context, unwindInfo);
    }

    CODEGEN_ASSERT(liveAllocations == 0);

    for (uint8_t* block : blocks)
        freePages(block, blockSize);
}

CodeAllocationData CodeAllocator::allocate(const uint8_t* data, size_t dataSize, const uint8_t* code, size_t codeSize)
{
    // Function has to fit into a single block with unwinding information
    if (dataSize != 0)
    {
        if (alignToPageSize(kMaxReservedDataSize + dataSize) + codeSize > blockSize)
            return {};
    }
    else if (codeSize > blockSize - kMaxReservedDataSize)
    {
        return {};
    }

    // A freed range starts on a page boundary with no unwind information in front of it, so an allocation taking one
    // starts at its beginning
    size_t reusedSize = dataSize != 0 ? alignToPageSize(alignToPageSize(dataSize) + codeSize) : alignToPageSize(codeSize);
    uint8_t* reused = reusedSize != 0 ? takeFreeRange(reusedSize) : nullptr;

    size_t startOffset = 0;
    size_t codeOffset;
    size_t dataOffset;
    size_t pageAlignedSize;
    size_t totalSize;

    if (reused == nullptr)
    {
        // Data and code sections occupy separate page ranges so that data can be made read-only
        // and code can be made executable independently. The code section starts on the first page
        // boundary after the unwind info header and data.
        size_t neededSize = dataSize != 0 ? alignToPageSize(dataSize) + codeSize : codeSize;

        // We might need a new block
        if (neededSize > size_t(blockEnd - blockPos))
        {
            if (!allocateNewBlock(startOffset))
                return {};

            if (dataSize != 0)
                CODEGEN_ASSERT(alignToPageSize(startOffset + dataSize) + codeSize <= size_t(blockEnd - blockPos));
            else
                CODEGEN_ASSERT(codeSize <= size_t(blockEnd - blockPos));
        }
    }

    uint8_t* allocationStart = reused != nullptr ? reused : blockPos;

    if (dataSize != 0)
    {
        codeOffset = alignToPageSize(startOffset + dataSize);
        dataOffset = codeOffset - dataSize;
        totalSize = alignToPageSize(dataSize) + codeSize;
        pageAlignedSize = alignToPageSize(codeOffset + codeSize);
    }
    else
    {
        // No data to protect — code starts directly after the unwind info header
        totalSize = codeSize;
        dataOffset = startOffset;
        codeOffset = startOffset;
        pageAlignedSize = alignToPageSize(startOffset + totalSize);
    }

    CODEGEN_ASSERT((uintptr_t(allocationStart) & (kPageSize - 1)) == 0); // Allocation starts on page boundary
    CODEGEN_ASSERT(reused == nullptr || pageAlignedSize == reusedSize);

    if (dataSize != 0)
        memcpy(allocationStart + dataOffset, data, dataSize);
    if (codeSize != 0)
        memcpy(allocationStart + codeOffset, code, codeSize);

    if (dataSize != 0)
    {
        // Make data pages read-only and code pages executable independently
        if (!makePagesReadOnly(allocationStart, codeOffset))
            return {};
        if (!makePagesExecutable(allocationStart + codeOffset, pageAlignedSize - codeOffset))
            return {};
    }
    else
    {
        if (!makePagesExecutable(allocationStart, pageAlignedSize))
            return {};
    }

    liveAllocations++;

    flushInstructionCache(allocationStart + codeOffset, codeSize);

    CodeAllocationData result;

    result.start = allocationStart + startOffset;
    result.size = totalSize;
    result.codeStart = allocationStart + codeOffset;

    result.allocationStart = allocationStart;
    result.allocationSize = pageAlignedSize;

    if (reused != nullptr)
        return result;

    // Ensure that future allocations from the block start from a page boundary.
    // This is important since we use W^X, and writing to the previous page would require briefly removing
    // executable bit from it, which may result in access violations if that code is being executed concurrently.
    if (pageAlignedSize <= size_t(blockEnd - blockPos))
    {
        blockPos += pageAlignedSize;
        CODEGEN_ASSERT((uintptr_t(blockPos) & (kPageSize - 1)) == 0);
        CODEGEN_ASSERT(blockPos <= blockEnd);
    }
    else
    {
        // Future allocations will need to allocate fresh blocks
        blockPos = blockEnd;
    }

    return result;
}

void CodeAllocator::deallocate(CodeAllocationData codeAllocationData)
{
    if (codeAllocationData.allocationStart == nullptr)
        return;

    [[maybe_unused]] bool result = makePagesNotExecutable(codeAllocationData.allocationStart, codeAllocationData.allocationSize);
    CODEGEN_ASSERT(result);

    CODEGEN_ASSERT(liveAllocations != 0);
    liveAllocations--;

    uint8_t* start = codeAllocationData.allocationStart;
    uint8_t* end = codeAllocationData.allocationStart + codeAllocationData.allocationSize;

    size_t block = blockIndexOf(start);
    CODEGEN_ASSERT(block < blocks.size());

    // The pages at the start of a block hold its unwind information, which stays for as long as the block does
    uint8_t* headerEnd = blocks[block] + blockHeaderSizes[block];
    if (start < headerEnd)
        start = headerEnd;

    if (start >= end)
        return;

    releasePagesImpl(start, size_t(end - start));
    addFreeRange(start, size_t(end - start));
}

uint8_t* CodeAllocator::takeFreeRange(size_t size)
{
    CODEGEN_ASSERT(size == alignToPageSize(size));

    for (auto it = freeRanges.begin(); it != freeRanges.end(); ++it)
    {
        if (it->second < size)
            continue;

        uint8_t* start = it->first;
        size_t rest = it->second - size;

        if (!reclaimPagesImpl(start, size))
            return nullptr;

        freeRanges.erase(it);

        if (rest != 0)
            freeRanges.emplace(start + size, rest);

        return start;
    }

    return nullptr;
}

void CodeAllocator::addFreeRange(uint8_t* start, size_t size)
{
    size_t block = blockIndexOf(start);

    auto next = freeRanges.lower_bound(start);

    if (next != freeRanges.end() && next->first == start + size && blockIndexOf(next->first) == block)
    {
        size += next->second;
        next = freeRanges.erase(next);
    }

    if (next != freeRanges.begin())
    {
        auto prev = std::prev(next);

        if (prev->first + prev->second == start && blockIndexOf(prev->first) == block)
        {
            prev->second += size;
            return;
        }
    }

    freeRanges.emplace(start, size);
}

size_t CodeAllocator::blockIndexOf(const uint8_t* mem) const
{
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        if (mem >= blocks[i] && mem < blocks[i] + blockSize)
            return i;
    }

    return blocks.size();
}

bool CodeAllocator::allocateNewBlock(size_t& unwindInfoSize)
{
    // Stop allocating once we reach a global limit
    if ((blocks.size() + 1) * blockSize > maxTotalSize)
        return false;

    uint8_t* block = allocatePages(blockSize);

    if (!block)
        return false;

    blockPos = block;
    blockEnd = block + blockSize;

    blocks.push_back(block);
    blockHeaderSizes.push_back(0);

    if (createBlockUnwindInfo)
    {
        void* unwindInfo = createBlockUnwindInfo(context, block, blockSize, unwindInfoSize);

        // 'Round up' to preserve alignment of the following data and code
        unwindInfoSize = (unwindInfoSize + (kCodeAlignment - 1)) & ~(kCodeAlignment - 1);

        CODEGEN_ASSERT(unwindInfoSize <= kMaxReservedDataSize);

        if (!unwindInfo)
            return false;

        unwindInfos.push_back(unwindInfo);
        blockHeaderSizes.back() = alignToPageSize(unwindInfoSize);
    }

    return true;
}

uint8_t* CodeAllocator::allocatePages(size_t size) const
{
    const size_t pageAlignedSize = alignToPageSize(size);

    uint8_t* const mem = allocatePagesImpl(pageAlignedSize);
    if (mem == nullptr)
        return nullptr;

    if (allocationCallback)
        allocationCallback(allocationCallbackContext, nullptr, 0, mem, pageAlignedSize);

    return mem;
}

void CodeAllocator::freePages(uint8_t* mem, size_t size) const
{
    const size_t pageAlignedSize = alignToPageSize(size);

    if (allocationCallback)
        allocationCallback(allocationCallbackContext, mem, pageAlignedSize, nullptr, 0);

    freePagesImpl(mem, pageAlignedSize);
}

} // namespace CodeGen
} // namespace Luau
