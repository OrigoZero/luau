// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#pragma once

#include "Luau/SmallVector.h"

#include <stddef.h>
#include <stdint.h>
#include <memory>
#include <string>
#include <vector>

namespace Luau
{
namespace CodeGen
{

// WebAssembly binary emitter: byte writer with LEB128, function body builder with typed local pools and the structured control ops, and a module
// builder for the sections a generated code module needs (type, import, function, export, code).
// It has no dependency on the machine-code backends and builds for every target, wasm32 included.

enum class WasmValType : uint8_t
{
    I32 = 0x7f,
    I64 = 0x7e,
    F32 = 0x7d,
    F64 = 0x7c,
    V128 = 0x7b,
    FuncRef = 0x70,
};

struct WasmFuncType
{
    SmallVector<WasmValType, 6> params;
    SmallVector<WasmValType, 6> results;
};

bool operator==(const WasmFuncType& a, const WasmFuncType& b);

class WasmByteWriter
{
public:
    void u8(uint8_t value);
    void u32(uint32_t value); // unsigned LEB128
    void s32(int32_t value);  // signed LEB128
    void s64(int64_t value);  // signed LEB128
    void f32(float value);    // 4 raw little-endian bytes, the bit pattern is kept
    void f64(double value);   // 8 raw little-endian bytes, the bit pattern is kept
    void name(const char* value);               // LEB128 byte length, then the bytes
    void raw(const uint8_t* data, size_t size); // the bytes as they are

    size_t size() const
    {
        return bytes.size();
    }

    const std::vector<uint8_t>& data() const
    {
        return bytes;
    }

private:
    std::vector<uint8_t> bytes;
};

// Opcodes: the numeric instructions are named as the specification names them, with '.' written as '_'.
// The 0xfc prefixed (saturating conversions, bulk memory) and 0xfd prefixed (simd) instructions hold their sub-opcode.
namespace WasmOp
{
constexpr uint8_t unreachable = 0x00, nop = 0x01, block = 0x02, loop = 0x03, if_ = 0x04, else_ = 0x05, end = 0x0b, br = 0x0c, br_if = 0x0d,
                  br_table = 0x0e, return_ = 0x0f, call = 0x10, call_indirect = 0x11, drop = 0x1a, select = 0x1b;
constexpr uint8_t local_get = 0x20, local_set = 0x21, local_tee = 0x22, global_get = 0x23, global_set = 0x24;

constexpr uint8_t i32_load = 0x28, i64_load = 0x29, f32_load = 0x2a, f64_load = 0x2b, i32_load8_s = 0x2c, i32_load8_u = 0x2d, i32_load16_s = 0x2e,
                  i32_load16_u = 0x2f, i64_load8_s = 0x30, i64_load8_u = 0x31, i64_load16_s = 0x32, i64_load16_u = 0x33, i64_load32_s = 0x34,
                  i64_load32_u = 0x35, i32_store = 0x36, i64_store = 0x37, f32_store = 0x38, f64_store = 0x39, i32_store8 = 0x3a, i32_store16 = 0x3b,
                  i64_store8 = 0x3c, i64_store16 = 0x3d, i64_store32 = 0x3e;

constexpr uint8_t i32_const = 0x41, i64_const = 0x42, f32_const = 0x43, f64_const = 0x44;

constexpr uint8_t i32_eqz = 0x45, i32_eq = 0x46, i32_ne = 0x47, i32_lt_s = 0x48, i32_lt_u = 0x49, i32_gt_s = 0x4a, i32_gt_u = 0x4b, i32_le_s = 0x4c,
                  i32_le_u = 0x4d, i32_ge_s = 0x4e, i32_ge_u = 0x4f;
constexpr uint8_t i64_eqz = 0x50, i64_eq = 0x51, i64_ne = 0x52, i64_lt_s = 0x53, i64_lt_u = 0x54, i64_gt_s = 0x55, i64_gt_u = 0x56, i64_le_s = 0x57,
                  i64_le_u = 0x58, i64_ge_s = 0x59, i64_ge_u = 0x5a;
constexpr uint8_t f32_eq = 0x5b, f32_ne = 0x5c, f32_lt = 0x5d, f32_gt = 0x5e, f32_le = 0x5f, f32_ge = 0x60;
constexpr uint8_t f64_eq = 0x61, f64_ne = 0x62, f64_lt = 0x63, f64_gt = 0x64, f64_le = 0x65, f64_ge = 0x66;

constexpr uint8_t i32_clz = 0x67, i32_ctz = 0x68, i32_popcnt = 0x69, i32_add = 0x6a, i32_sub = 0x6b, i32_mul = 0x6c, i32_div_s = 0x6d,
                  i32_div_u = 0x6e, i32_rem_s = 0x6f, i32_rem_u = 0x70, i32_and = 0x71, i32_or = 0x72, i32_xor = 0x73, i32_shl = 0x74,
                  i32_shr_s = 0x75, i32_shr_u = 0x76, i32_rotl = 0x77, i32_rotr = 0x78;
constexpr uint8_t i64_clz = 0x79, i64_ctz = 0x7a, i64_popcnt = 0x7b, i64_add = 0x7c, i64_sub = 0x7d, i64_mul = 0x7e, i64_div_s = 0x7f,
                  i64_div_u = 0x80, i64_rem_s = 0x81, i64_rem_u = 0x82, i64_and = 0x83, i64_or = 0x84, i64_xor = 0x85, i64_shl = 0x86,
                  i64_shr_s = 0x87, i64_shr_u = 0x88, i64_rotl = 0x89, i64_rotr = 0x8a;
constexpr uint8_t f32_abs = 0x8b, f32_neg = 0x8c, f32_ceil = 0x8d, f32_floor = 0x8e, f32_trunc = 0x8f, f32_nearest = 0x90, f32_sqrt = 0x91,
                  f32_add = 0x92, f32_sub = 0x93, f32_mul = 0x94, f32_div = 0x95, f32_min = 0x96, f32_max = 0x97, f32_copysign = 0x98;
constexpr uint8_t f64_abs = 0x99, f64_neg = 0x9a, f64_ceil = 0x9b, f64_floor = 0x9c, f64_trunc = 0x9d, f64_nearest = 0x9e, f64_sqrt = 0x9f,
                  f64_add = 0xa0, f64_sub = 0xa1, f64_mul = 0xa2, f64_div = 0xa3, f64_min = 0xa4, f64_max = 0xa5, f64_copysign = 0xa6;

constexpr uint8_t i32_wrap_i64 = 0xa7, i32_trunc_f32_s = 0xa8, i32_trunc_f32_u = 0xa9, i32_trunc_f64_s = 0xaa, i32_trunc_f64_u = 0xab,
                  i64_extend_i32_s = 0xac, i64_extend_i32_u = 0xad, i64_trunc_f32_s = 0xae, i64_trunc_f32_u = 0xaf, i64_trunc_f64_s = 0xb0,
                  i64_trunc_f64_u = 0xb1, f32_convert_i32_s = 0xb2, f32_convert_i32_u = 0xb3, f32_convert_i64_s = 0xb4, f32_convert_i64_u = 0xb5,
                  f32_demote_f64 = 0xb6, f64_convert_i32_s = 0xb7, f64_convert_i32_u = 0xb8, f64_convert_i64_s = 0xb9, f64_convert_i64_u = 0xba,
                  f64_promote_f32 = 0xbb, i32_reinterpret_f32 = 0xbc, i64_reinterpret_f64 = 0xbd, f32_reinterpret_i32 = 0xbe,
                  f64_reinterpret_i64 = 0xbf;
constexpr uint8_t i32_extend8_s = 0xc0, i32_extend16_s = 0xc1, i64_extend8_s = 0xc2, i64_extend16_s = 0xc3, i64_extend32_s = 0xc4;

// prefix 0xfc
constexpr uint8_t prefix_misc = 0xfc;
constexpr uint8_t i32_trunc_sat_f32_s = 0, i32_trunc_sat_f32_u = 1, i32_trunc_sat_f64_s = 2, i32_trunc_sat_f64_u = 3, i64_trunc_sat_f32_s = 4,
                  i64_trunc_sat_f32_u = 5, i64_trunc_sat_f64_s = 6, i64_trunc_sat_f64_u = 7, memory_copy = 10, memory_fill = 11;

// prefix 0xfd
constexpr uint8_t prefix_simd = 0xfd;
constexpr uint8_t v128_load = 0x00, v128_store = 0x0b, v128_const = 0x0c, i8x16_shuffle = 0x0d, i32x4_splat = 0x11, f32x4_splat = 0x13,
                  i32x4_extract_lane = 0x1b, i32x4_replace_lane = 0x1c, f32x4_extract_lane = 0x1f, f32x4_replace_lane = 0x20, f32x4_eq = 0x41,
                  f32x4_ne = 0x42, f32x4_lt = 0x43, f32x4_gt = 0x44, f32x4_le = 0x45, f32x4_ge = 0x46, v128_not = 0x4d, v128_and = 0x4e,
                  v128_andnot = 0x4f, v128_or = 0x50, v128_xor = 0x51, v128_bitselect = 0x52, v128_any_true = 0x53, f32x4_ceil = 0x67,
                  f32x4_floor = 0x68, f32x4_trunc = 0x69, f32x4_nearest = 0x6a, i32x4_add = 0xae, i32x4_sub = 0xb1, i32x4_mul = 0xb5,
                  f32x4_abs = 0xe0, f32x4_neg = 0xe1, f32x4_sqrt = 0xe3, f32x4_add = 0xe4, f32x4_sub = 0xe5, f32x4_mul = 0xe6, f32x4_div = 0xe7,
                  f32x4_min = 0xe8, f32x4_max = 0xe9, f32x4_pmin = 0xea, f32x4_pmax = 0xeb;
} // namespace WasmOp

// Builds the body of one function. Parameters are locals 0..N-1; takeLocal() hands out the locals after them.
// The builder does not type-check the instructions it is given: a module is checked by the engine's WebAssembly validator.
class WasmFunctionBuilder
{
public:
    WasmFunctionBuilder(const WasmFuncType& type, uint32_t functionIndex);

    // The function's index in the module's function index space (what call() takes).
    uint32_t index() const
    {
        return functionIndex;
    }

    uint32_t param(uint32_t i) const;

    // A local of the type: one returned to the free list by freeLocal, or a new one.
    uint32_t takeLocal(WasmValType type);
    void freeLocal(uint32_t local);
    uint32_t localCount() const; // parameters and locals

    // Control. Block, loop and if take no result, or one result of the type given.
    void block();
    void block(WasmValType result);
    void loop();
    void loop(WasmValType result);
    void if_();
    void if_(WasmValType result);
    void else_();
    void end();
    void br(uint32_t depth);
    void brIf(uint32_t depth);
    void brTable(const std::vector<uint32_t>& depths, uint32_t defaultDepth);
    void return_();
    void unreachable();
    uint32_t depth() const; // blocks, loops and ifs open (the function's own block not counted)

    // Values and memory
    void localGet(uint32_t local);
    void localSet(uint32_t local);
    void localTee(uint32_t local);
    void i32Const(int32_t value);
    void i64Const(int64_t value);
    void f32Const(float value);
    void f64Const(double value);
    void v128Const(const uint8_t value[16]);

    // Loads and stores: the alignment is the base 2 logarithm of the byte alignment (the memarg's encoding)
    void load(uint8_t opcode, uint32_t alignLog2, uint32_t offset);
    void store(uint8_t opcode, uint32_t alignLog2, uint32_t offset);
    void v128Load(uint32_t alignLog2, uint32_t offset);
    void v128Store(uint32_t alignLog2, uint32_t offset);

    void op(uint8_t opcode);                       // an instruction without immediates
    void prefixed(uint8_t prefix, uint32_t subop); // 0xfc and 0xfd instructions without immediates
    void laneOp(uint32_t simdSubop, uint8_t lane); // extract_lane, replace_lane
    void shuffle(const uint8_t lanes[16]);         // i8x16.shuffle
    void memoryCopy();                             // memory 0 to memory 0
    void memoryFill();                             // memory 0

    void call(uint32_t funcIndex);
    void callIndirect(uint32_t typeIndex, uint32_t tableIndex);
    void drop();
    void select();

    // The local declarations (run-length groups by type), the body and the closing end, size-prefixed.
    // Every block, loop and if has to be closed.
    void finish(WasmByteWriter& out) const;

private:
    static size_t poolOf(WasmValType type);

    WasmByteWriter body;
    SmallVector<WasmValType, 16> localTypes; // the locals after the parameters
    std::vector<uint32_t> freeLocals[5];
    uint32_t paramCount;
    uint32_t functionIndex;
    uint32_t openBlocks = 0;
};

class WasmModuleBuilder
{
public:
    // A function type, shared by every function and import that states the same one.
    uint32_t type(const WasmFuncType& type);

    // Imports. Function imports come first in the function index space, so every importFunc has to be called before the first addFunction:
    // the indices call() takes are final once the first function is added. The returned value is the function's index.
    uint32_t importFunc(const char* module, const char* name, uint32_t typeIndex);
    // "env"."memory": a memory of minPages to maxPages pages, shared (the max is required by the engine's shared memory)
    void importSharedMemory(uint32_t minPages, uint32_t maxPages);
    void importMemory(uint32_t minPages, uint32_t maxPages);
    // "env"."table": a funcref table of at least minSize elements, no maximum
    void importTable(uint32_t minSize);

    // A function of the type, exported under the name when it is not null. The reference stays valid until finish.
    WasmFunctionBuilder& addFunction(uint32_t typeIndex, const char* exportName);

    // The index the next addFunction takes.
    uint32_t nextFunctionIndex() const;

    // The module: sections 1 (type), 2 (import, when there are imports), 3 (function), 7 (export) and 10 (code)
    std::vector<uint8_t> finish() const;

private:
    struct Import
    {
        enum Kind : uint8_t
        {
            Func,
            Memory,
            Table,
        };

        Kind kind;
        std::string module;
        std::string name;
        uint32_t typeIndex = 0;
        uint32_t min = 0;
        uint32_t max = 0;
        bool shared = false;
    };

    struct Function
    {
        uint32_t typeIndex;
        std::string exportName;
        bool exported;
        std::unique_ptr<WasmFunctionBuilder> builder;
    };

    std::vector<WasmFuncType> types;
    std::vector<Import> imports;
    std::vector<Function> functions;
    uint32_t funcImportCount = 0;
};

} // namespace CodeGen
} // namespace Luau
