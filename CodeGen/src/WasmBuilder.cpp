// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#include "Luau/WasmBuilder.h"

#include "Luau/CodeGenCommon.h"

#include <string.h>

namespace Luau
{
namespace CodeGen
{

namespace
{

// Section ids
constexpr uint8_t kSectionType = 1;
constexpr uint8_t kSectionImport = 2;
constexpr uint8_t kSectionFunction = 3;
constexpr uint8_t kSectionExport = 7;
constexpr uint8_t kSectionCode = 10;

// Import and export kinds
constexpr uint8_t kKindFunc = 0x00;
constexpr uint8_t kKindTable = 0x01;
constexpr uint8_t kKindMemory = 0x02;

constexpr uint8_t kFuncTypeForm = 0x60;
constexpr uint8_t kBlockTypeEmpty = 0x40;

// Limits flags
constexpr uint8_t kLimitsMin = 0x00;
constexpr uint8_t kLimitsMinMax = 0x01;
constexpr uint8_t kLimitsSharedMinMax = 0x03;

void writeSection(WasmByteWriter& out, uint8_t id, const WasmByteWriter& contents)
{
    out.u8(id);
    out.u32(uint32_t(contents.size()));
    out.raw(contents.data().data(), contents.size());
}

void writeValTypes(WasmByteWriter& out, const SmallVector<WasmValType, 6>& types)
{
    out.u32(types.size());

    for (WasmValType t : types)
        out.u8(uint8_t(t));
}

} // namespace

bool operator==(const WasmFuncType& a, const WasmFuncType& b)
{
    if (a.params.size() != b.params.size() || a.results.size() != b.results.size())
        return false;

    for (unsigned i = 0; i < a.params.size(); ++i)
    {
        if (a.params[i] != b.params[i])
            return false;
    }

    for (unsigned i = 0; i < a.results.size(); ++i)
    {
        if (a.results[i] != b.results[i])
            return false;
    }

    return true;
}

void WasmByteWriter::u8(uint8_t value)
{
    bytes.push_back(value);
}

void WasmByteWriter::u32(uint32_t value)
{
    do
    {
        uint8_t byte = value & 0x7f;
        value >>= 7;

        if (value != 0)
            byte |= 0x80;

        bytes.push_back(byte);
    } while (value != 0);
}

void WasmByteWriter::s32(int32_t value)
{
    s64(value);
}

void WasmByteWriter::s64(int64_t value)
{
    for (;;)
    {
        uint8_t byte = value & 0x7f;
        value >>= 7; // arithmetic shift: the sign bits stay

        bool done = (value == 0 && (byte & 0x40) == 0) || (value == -1 && (byte & 0x40) != 0);

        if (!done)
            byte |= 0x80;

        bytes.push_back(byte);

        if (done)
            return;
    }
}

void WasmByteWriter::f32(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));

    for (int i = 0; i < 4; ++i)
        bytes.push_back(uint8_t(bits >> (8 * i)));
}

void WasmByteWriter::f64(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));

    for (int i = 0; i < 8; ++i)
        bytes.push_back(uint8_t(bits >> (8 * i)));
}

void WasmByteWriter::name(const char* value)
{
    size_t length = strlen(value);
    CODEGEN_ASSERT(length <= 0xffffffffu);

    u32(uint32_t(length));
    raw(reinterpret_cast<const uint8_t*>(value), length);
}

void WasmByteWriter::raw(const uint8_t* data, size_t size)
{
    bytes.insert(bytes.end(), data, data + size);
}

WasmFunctionBuilder::WasmFunctionBuilder(const WasmFuncType& type, uint32_t functionIndex)
    : paramCount(type.params.size())
    , functionIndex(functionIndex)
{
    for (WasmValType t : type.params)
        localTypes.push_back(t);
}

uint32_t WasmFunctionBuilder::param(uint32_t i) const
{
    CODEGEN_ASSERT(i < paramCount);
    return i;
}

size_t WasmFunctionBuilder::poolOf(WasmValType type)
{
    switch (type)
    {
    case WasmValType::I32:
        return 0;
    case WasmValType::I64:
        return 1;
    case WasmValType::F32:
        return 2;
    case WasmValType::F64:
        return 3;
    case WasmValType::V128:
        return 4;
    case WasmValType::FuncRef:
        break;
    }

    CODEGEN_ASSERT(!"a local holds a number or a vector");
    return 0;
}

uint32_t WasmFunctionBuilder::takeLocal(WasmValType type)
{
    std::vector<uint32_t>& pool = freeLocals[poolOf(type)];

    if (!pool.empty())
    {
        uint32_t local = pool.back();
        pool.pop_back();
        return local;
    }

    localTypes.push_back(type);
    return localTypes.size() - 1;
}

void WasmFunctionBuilder::freeLocal(uint32_t local)
{
    CODEGEN_ASSERT(local >= paramCount && local < localTypes.size());

    std::vector<uint32_t>& pool = freeLocals[poolOf(localTypes[local])];

    for (uint32_t freed : pool)
        CODEGEN_ASSERT(freed != local);

    pool.push_back(local);
}

uint32_t WasmFunctionBuilder::localCount() const
{
    return localTypes.size();
}

void WasmFunctionBuilder::block()
{
    body.u8(WasmOp::block);
    body.u8(kBlockTypeEmpty);
    openBlocks++;
}

void WasmFunctionBuilder::block(WasmValType result)
{
    body.u8(WasmOp::block);
    body.u8(uint8_t(result));
    openBlocks++;
}

void WasmFunctionBuilder::loop()
{
    body.u8(WasmOp::loop);
    body.u8(kBlockTypeEmpty);
    openBlocks++;
}

void WasmFunctionBuilder::loop(WasmValType result)
{
    body.u8(WasmOp::loop);
    body.u8(uint8_t(result));
    openBlocks++;
}

void WasmFunctionBuilder::if_()
{
    body.u8(WasmOp::if_);
    body.u8(kBlockTypeEmpty);
    openBlocks++;
}

void WasmFunctionBuilder::if_(WasmValType result)
{
    body.u8(WasmOp::if_);
    body.u8(uint8_t(result));
    openBlocks++;
}

void WasmFunctionBuilder::else_()
{
    CODEGEN_ASSERT(openBlocks > 0);
    body.u8(WasmOp::else_);
}

void WasmFunctionBuilder::end()
{
    CODEGEN_ASSERT(openBlocks > 0);
    body.u8(WasmOp::end);
    openBlocks--;
}

void WasmFunctionBuilder::br(uint32_t depth)
{
    body.u8(WasmOp::br);
    body.u32(depth);
}

void WasmFunctionBuilder::brIf(uint32_t depth)
{
    body.u8(WasmOp::br_if);
    body.u32(depth);
}

void WasmFunctionBuilder::brTable(const std::vector<uint32_t>& depths, uint32_t defaultDepth)
{
    body.u8(WasmOp::br_table);
    body.u32(uint32_t(depths.size()));

    for (uint32_t depth : depths)
        body.u32(depth);

    body.u32(defaultDepth);
}

void WasmFunctionBuilder::return_()
{
    body.u8(WasmOp::return_);
}

void WasmFunctionBuilder::unreachable()
{
    body.u8(WasmOp::unreachable);
}

uint32_t WasmFunctionBuilder::depth() const
{
    return openBlocks;
}

void WasmFunctionBuilder::localGet(uint32_t local)
{
    CODEGEN_ASSERT(local < localTypes.size());
    body.u8(WasmOp::local_get);
    body.u32(local);
}

void WasmFunctionBuilder::localSet(uint32_t local)
{
    CODEGEN_ASSERT(local < localTypes.size());
    body.u8(WasmOp::local_set);
    body.u32(local);
}

void WasmFunctionBuilder::localTee(uint32_t local)
{
    CODEGEN_ASSERT(local < localTypes.size());
    body.u8(WasmOp::local_tee);
    body.u32(local);
}

void WasmFunctionBuilder::i32Const(int32_t value)
{
    body.u8(WasmOp::i32_const);
    body.s32(value);
}

void WasmFunctionBuilder::i64Const(int64_t value)
{
    body.u8(WasmOp::i64_const);
    body.s64(value);
}

void WasmFunctionBuilder::f32Const(float value)
{
    body.u8(WasmOp::f32_const);
    body.f32(value);
}

void WasmFunctionBuilder::f64Const(double value)
{
    body.u8(WasmOp::f64_const);
    body.f64(value);
}

void WasmFunctionBuilder::v128Const(const uint8_t value[16])
{
    body.u8(WasmOp::prefix_simd);
    body.u32(WasmOp::v128_const);
    body.raw(value, 16);
}

void WasmFunctionBuilder::load(uint8_t opcode, uint32_t alignLog2, uint32_t offset)
{
    body.u8(opcode);
    body.u32(alignLog2);
    body.u32(offset);
}

void WasmFunctionBuilder::store(uint8_t opcode, uint32_t alignLog2, uint32_t offset)
{
    body.u8(opcode);
    body.u32(alignLog2);
    body.u32(offset);
}

void WasmFunctionBuilder::v128Load(uint32_t alignLog2, uint32_t offset)
{
    body.u8(WasmOp::prefix_simd);
    body.u32(WasmOp::v128_load);
    body.u32(alignLog2);
    body.u32(offset);
}

void WasmFunctionBuilder::v128Store(uint32_t alignLog2, uint32_t offset)
{
    body.u8(WasmOp::prefix_simd);
    body.u32(WasmOp::v128_store);
    body.u32(alignLog2);
    body.u32(offset);
}

void WasmFunctionBuilder::op(uint8_t opcode)
{
    body.u8(opcode);
}

void WasmFunctionBuilder::prefixed(uint8_t prefix, uint32_t subop)
{
    CODEGEN_ASSERT(prefix == WasmOp::prefix_misc || prefix == WasmOp::prefix_simd);
    body.u8(prefix);
    body.u32(subop);
}

void WasmFunctionBuilder::laneOp(uint32_t simdSubop, uint8_t lane)
{
    body.u8(WasmOp::prefix_simd);
    body.u32(simdSubop);
    body.u8(lane);
}

void WasmFunctionBuilder::shuffle(const uint8_t lanes[16])
{
    body.u8(WasmOp::prefix_simd);
    body.u32(WasmOp::i8x16_shuffle);
    body.raw(lanes, 16);
}

void WasmFunctionBuilder::memoryCopy()
{
    body.u8(WasmOp::prefix_misc);
    body.u32(WasmOp::memory_copy);
    body.u8(0); // destination memory
    body.u8(0); // source memory
}

void WasmFunctionBuilder::memoryFill()
{
    body.u8(WasmOp::prefix_misc);
    body.u32(WasmOp::memory_fill);
    body.u8(0); // memory
}

void WasmFunctionBuilder::call(uint32_t funcIndex)
{
    body.u8(WasmOp::call);
    body.u32(funcIndex);
}

void WasmFunctionBuilder::callIndirect(uint32_t typeIndex, uint32_t tableIndex)
{
    body.u8(WasmOp::call_indirect);
    body.u32(typeIndex);
    body.u32(tableIndex);
}

void WasmFunctionBuilder::drop()
{
    body.u8(WasmOp::drop);
}

void WasmFunctionBuilder::select()
{
    body.u8(WasmOp::select);
}

void WasmFunctionBuilder::finish(WasmByteWriter& out) const
{
    CODEGEN_ASSERT(openBlocks == 0);

    WasmByteWriter entry;

    // Local declarations: runs of locals of one type
    std::vector<std::pair<uint32_t, WasmValType>> groups;

    for (unsigned i = paramCount; i < localTypes.size(); ++i)
    {
        if (!groups.empty() && groups.back().second == localTypes[i])
            groups.back().first++;
        else
            groups.push_back({1, localTypes[i]});
    }

    entry.u32(uint32_t(groups.size()));

    for (const auto& group : groups)
    {
        entry.u32(group.first);
        entry.u8(uint8_t(group.second));
    }

    entry.raw(body.data().data(), body.size());
    entry.u8(WasmOp::end);

    out.u32(uint32_t(entry.size()));
    out.raw(entry.data().data(), entry.size());
}

uint32_t WasmModuleBuilder::type(const WasmFuncType& type)
{
    for (size_t i = 0; i < types.size(); ++i)
    {
        if (types[i] == type)
            return uint32_t(i);
    }

    types.push_back(type);
    return uint32_t(types.size() - 1);
}

uint32_t WasmModuleBuilder::importFunc(const char* module, const char* name, uint32_t typeIndex)
{
    CODEGEN_ASSERT(functions.empty());
    CODEGEN_ASSERT(typeIndex < types.size());

    Import import;
    import.kind = Import::Func;
    import.module = module;
    import.name = name;
    import.typeIndex = typeIndex;
    imports.push_back(std::move(import));

    return funcImportCount++;
}

void WasmModuleBuilder::importSharedMemory(uint32_t minPages, uint32_t maxPages)
{
    CODEGEN_ASSERT(minPages <= maxPages);

    Import import;
    import.kind = Import::Memory;
    import.module = "env";
    import.name = "memory";
    import.min = minPages;
    import.max = maxPages;
    import.shared = true;
    imports.push_back(std::move(import));
}

void WasmModuleBuilder::importMemory(uint32_t minPages, uint32_t maxPages)
{
    CODEGEN_ASSERT(minPages <= maxPages);

    Import import;
    import.kind = Import::Memory;
    import.module = "env";
    import.name = "memory";
    import.min = minPages;
    import.max = maxPages;
    imports.push_back(std::move(import));
}

void WasmModuleBuilder::importTable(uint32_t minSize)
{
    Import import;
    import.kind = Import::Table;
    import.module = "env";
    import.name = "table";
    import.min = minSize;
    imports.push_back(std::move(import));
}

WasmFunctionBuilder& WasmModuleBuilder::addFunction(uint32_t typeIndex, const char* exportName)
{
    CODEGEN_ASSERT(typeIndex < types.size());

    Function function;
    function.typeIndex = typeIndex;
    function.exported = exportName != nullptr;

    if (exportName)
        function.exportName = exportName;

    function.builder = std::make_unique<WasmFunctionBuilder>(types[typeIndex], nextFunctionIndex());
    functions.push_back(std::move(function));

    return *functions.back().builder;
}

uint32_t WasmModuleBuilder::nextFunctionIndex() const
{
    return funcImportCount + uint32_t(functions.size());
}

std::vector<uint8_t> WasmModuleBuilder::finish() const
{
    WasmByteWriter out;

    // magic, version 1
    static const uint8_t header[] = {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00};
    out.raw(header, sizeof(header));

    {
        WasmByteWriter section;
        section.u32(uint32_t(types.size()));

        for (const WasmFuncType& t : types)
        {
            section.u8(kFuncTypeForm);
            writeValTypes(section, t.params);
            writeValTypes(section, t.results);
        }

        writeSection(out, kSectionType, section);
    }

    if (!imports.empty())
    {
        WasmByteWriter section;
        section.u32(uint32_t(imports.size()));

        for (const Import& import : imports)
        {
            section.name(import.module.c_str());
            section.name(import.name.c_str());

            switch (import.kind)
            {
            case Import::Func:
                section.u8(kKindFunc);
                section.u32(import.typeIndex);
                break;
            case Import::Memory:
                section.u8(kKindMemory);
                section.u8(import.shared ? kLimitsSharedMinMax : kLimitsMinMax);
                section.u32(import.min);
                section.u32(import.max);
                break;
            case Import::Table:
                section.u8(kKindTable);
                section.u8(uint8_t(WasmValType::FuncRef));
                section.u8(kLimitsMin);
                section.u32(import.min);
                break;
            }
        }

        writeSection(out, kSectionImport, section);
    }

    {
        WasmByteWriter section;
        section.u32(uint32_t(functions.size()));

        for (const Function& function : functions)
            section.u32(function.typeIndex);

        writeSection(out, kSectionFunction, section);
    }

    {
        WasmByteWriter section;
        uint32_t exportCount = 0;

        for (const Function& function : functions)
            exportCount += function.exported ? 1 : 0;

        section.u32(exportCount);

        for (size_t i = 0; i < functions.size(); ++i)
        {
            if (!functions[i].exported)
                continue;

            section.name(functions[i].exportName.c_str());
            section.u8(kKindFunc);
            section.u32(funcImportCount + uint32_t(i));
        }

        writeSection(out, kSectionExport, section);
    }

    {
        WasmByteWriter section;
        section.u32(uint32_t(functions.size()));

        for (const Function& function : functions)
            function.builder->finish(section);

        writeSection(out, kSectionCode, section);
    }

    return out.data();
}

} // namespace CodeGen
} // namespace Luau
