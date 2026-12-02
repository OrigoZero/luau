// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#include "Luau/WasmBuilder.h"

#include "doctest.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

using namespace Luau::CodeGen;

namespace
{

std::string hex(const std::vector<uint8_t>& bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;

    for (uint8_t b : bytes)
    {
        out += digits[b >> 4];
        out += digits[b & 15];
    }

    return out;
}

std::string hex(const WasmByteWriter& writer)
{
    return hex(writer.data());
}

constexpr WasmValType tI32 = WasmValType::I32;
constexpr WasmValType tI64 = WasmValType::I64;
constexpr WasmValType tF32 = WasmValType::F32;
constexpr WasmValType tF64 = WasmValType::F64;
constexpr WasmValType tV128 = WasmValType::V128;

WasmFuncType sig(std::initializer_list<WasmValType> params, std::initializer_list<WasmValType> results)
{
    WasmFuncType t;

    for (WasmValType p : params)
        t.params.push_back(p);

    for (WasmValType r : results)
        t.results.push_back(r);

    return t;
}

const char* typeName(WasmValType t)
{
    switch (t)
    {
    case WasmValType::I32:
        return "i32";
    case WasmValType::I64:
        return "i64";
    case WasmValType::F32:
        return "f32";
    case WasmValType::F64:
        return "f64";
    default:
        return "v128";
    }
}

} // namespace

TEST_SUITE_BEGIN("WasmBuilder");

TEST_CASE("WasmLeb128Unsigned")
{
    struct Case
    {
        uint32_t value;
        const char* bytes;
    };

    const Case cases[] = {
        {0, "00"},
        {1, "01"},
        {127, "7f"},
        {128, "8001"},
        {255, "ff01"},
        {16383, "ff7f"},
        {16384, "808001"},
        {0x7fffffffu, "ffffffff07"},
        {0x80000000u, "8080808008"},
        {0xffffffffu, "ffffffff0f"},
    };

    for (const Case& c : cases)
    {
        WasmByteWriter w;
        w.u32(c.value);
        CHECK_MESSAGE(hex(w) == c.bytes, "u32 ", c.value);
    }
}

TEST_CASE("WasmLeb128Signed32")
{
    struct Case
    {
        int32_t value;
        const char* bytes;
    };

    const Case cases[] = {
        {0, "00"},
        {1, "01"},
        {-1, "7f"},
        {63, "3f"},
        {64, "c000"},
        {-64, "40"},
        {-65, "bf7f"},
        {127, "ff00"},
        {128, "8001"},
        {-128, "807f"},
        {INT32_MAX, "ffffffff07"},
        {INT32_MIN, "8080808078"},
    };

    for (const Case& c : cases)
    {
        WasmByteWriter w;
        w.s32(c.value);
        CHECK_MESSAGE(hex(w) == c.bytes, "s32 ", c.value);
    }
}

TEST_CASE("WasmLeb128Signed64")
{
    struct Case
    {
        int64_t value;
        const char* bytes;
    };

    const Case cases[] = {
        {0, "00"},
        {-1, "7f"},
        {63, "3f"},
        {64, "c000"},
        {-64, "40"},
        {-65, "bf7f"},
        {INT32_MAX, "ffffffff07"},
        {INT32_MIN, "8080808078"},
        {INT64_MAX, "ffffffffffffffffff00"},
        {INT64_MIN, "8080808080808080807f"},
    };

    for (const Case& c : cases)
    {
        WasmByteWriter w;
        w.s64(c.value);
        CHECK_MESSAGE(hex(w) == c.bytes, "s64 ", c.value);
    }
}

TEST_CASE("WasmFloatsAreRawLittleEndian")
{
    WasmByteWriter w;
    w.f32(1.5f);
    w.f64(1.5);
    w.f64(-0.0);
    CHECK(hex(w) == "0000c03f"
                    "000000000000f83f"
                    "0000000000000080");

    // a NaN payload survives
    uint32_t bits = 0x7fc12345u;
    float nan;
    memcpy(&nan, &bits, sizeof(nan));

    WasmByteWriter n;
    n.f32(nan);
    CHECK(hex(n) == "4523c17f");
}

TEST_CASE("WasmNameIsLengthPrefixed")
{
    WasmByteWriter w;
    w.name("memory");
    CHECK(hex(w) == "06" "6d656d6f7279");
}

TEST_CASE("WasmEmptyModuleMatchesTheReferenceEmitter")
{
    // the bytes of the prototype emitter (D:/AgentStorage/artifacts/zero/browser-luau/code-tier-proto/runtime/wasmemit.mjs) for the same module
    WasmModuleBuilder m;
    CHECK(hex(m.finish()) == "0061736d010000000101000301000701000a0100");
}

TEST_CASE("WasmLocalGetModuleMatchesTheReferenceEmitter")
{
    // (func (export "f") (param i32 i32) (result i32) local.get 1)
    WasmModuleBuilder m;
    uint32_t t = m.type(sig({tI32, tI32}, {tI32}));
    WasmFunctionBuilder& f = m.addFunction(t, "f");
    f.localGet(f.param(1));

    CHECK(hex(m.finish()) == "0061736d0100000001070160027f7f017f03020100070501016600000a0601040020010b");
}

TEST_CASE("WasmTypesAreDeduplicated")
{
    WasmModuleBuilder m;
    uint32_t a = m.type(sig({tI32, tI32}, {tI32}));
    uint32_t b = m.type(sig({tF64}, {}));
    uint32_t c = m.type(sig({tI32, tI32}, {tI32}));
    uint32_t d = m.type(sig({tI32, tI32}, {tI64}));
    uint32_t e = m.type(sig({}, {}));

    CHECK(a == 0);
    CHECK(b == 1);
    CHECK(c == a);
    CHECK(d == 2);
    CHECK(e == 3);
}

TEST_CASE("WasmImportsShapeTheFunctionIndexSpace")
{
    WasmModuleBuilder m;
    uint32_t tv = m.type(sig({}, {}));
    uint32_t ti = m.type(sig({tI32}, {tI32}));

    m.importSharedMemory(1, 65536);
    m.importTable(4);
    CHECK(m.importFunc("h", "a", tv) == 0);
    CHECK(m.importFunc("h", "b", ti) == 1);
    CHECK(m.nextFunctionIndex() == 2);

    WasmFunctionBuilder& f = m.addFunction(ti, "f");
    CHECK(f.index() == 2);
    f.localGet(0);
    CHECK(m.nextFunctionIndex() == 3);

    // type section, then import section: memory (flags 3: shared, min, max), table (funcref, min), two functions
    std::vector<uint8_t> bytes = m.finish();
    std::string h = hex(bytes);

    CHECK(h.find("03656e76" "066d656d6f7279" "0203" "01" "808004") != std::string::npos);              // "env" "memory": memory, shared with a max, min 1 max 65536
    CHECK(h.find("03656e76" "057461626c65" "0170" "0004") != std::string::npos);                       // "env" "table" funcref min 4
    CHECK(h.find("0168" "0161" "0000") != std::string::npos);                                          // "h" "a" func type 0
    CHECK(h.find("0168" "0162" "0001") != std::string::npos);                                          // "h" "b" func type 1
}

TEST_CASE("WasmLocalPoolsReuseFreedLocals")
{
    WasmModuleBuilder m;
    uint32_t t = m.type(sig({tI32, tF64}, {}));
    WasmFunctionBuilder& f = m.addFunction(t, nullptr);

    CHECK(f.param(0) == 0);
    CHECK(f.param(1) == 1);
    CHECK(f.localCount() == 2);

    uint32_t a = f.takeLocal(tI32);
    uint32_t b = f.takeLocal(tI32);
    uint32_t c = f.takeLocal(tF64);
    uint32_t d = f.takeLocal(tI64);
    CHECK(a == 2);
    CHECK(b == 3);
    CHECK(c == 4);
    CHECK(d == 5);

    f.freeLocal(b);
    f.freeLocal(c);
    CHECK(f.takeLocal(tF64) == c); // by type
    CHECK(f.takeLocal(tI32) == b);
    CHECK(f.takeLocal(tI32) == 6); // none free: a new one
    CHECK(f.takeLocal(tV128) == 7);
    CHECK(f.takeLocal(tF32) == 8);
    CHECK(f.localCount() == 9);

    // locals are declared as runs of one type: i32 x2 (2, 3), f64 (4), i64 (5), i32 (6), v128 (7), f32 (8)
    WasmByteWriter w;
    f.finish(w);
    CHECK(hex(w) == "0e" "06" "02" "7f" "01" "7c" "01" "7e" "01" "7f" "01" "7b" "01" "7d" "0b");
}

TEST_CASE("WasmControlOpsAreEncoded")
{
    WasmModuleBuilder m;
    uint32_t t = m.type(sig({}, {}));
    WasmFunctionBuilder& f = m.addFunction(t, nullptr);

    f.block();
    f.loop();
    f.if_();
    f.else_();
    f.end();
    CHECK(f.depth() == 2);
    f.br(1);
    f.brIf(0);
    f.brTable({0, 1, 300}, 2);
    f.end();
    f.block(tF64);
    f.end();
    f.loop(tI32);
    f.end();
    f.if_(tI64);
    f.end();
    f.end();
    CHECK(f.depth() == 0);
    f.return_();
    f.unreachable();
    f.drop();
    f.select();
    f.call(300);
    f.callIndirect(2, 0);

    WasmByteWriter w;
    f.finish(w);
    CHECK(hex(w) == "2a" "00"
                    "0240" "0340" "0440" "05" "0b"
                    "0c01" "0d00" "0e03" "00" "01" "ac02" "02"
                    "0b"
                    "027c" "0b"
                    "037f" "0b"
                    "047e" "0b"
                    "0b"
                    "0f" "00" "1a" "1b"
                    "10ac02" "110200"
                    "0b");
}

TEST_CASE("WasmConstantsAreEncoded")
{
    WasmModuleBuilder m;
    uint32_t t = m.type(sig({}, {}));
    WasmFunctionBuilder& f = m.addFunction(t, nullptr);

    f.i32Const(-65);
    f.i64Const(INT64_MIN);
    f.f32Const(1.5f);
    f.f64Const(1.5);
    uint8_t v[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    f.v128Const(v);

    WasmByteWriter w;
    f.finish(w);
    CHECK(hex(w) == "30" "00"
                    "41bf7f"
                    "42808080808080808080" "7f"
                    "430000c03f"
                    "44000000000000f83f"
                    "fd0c000102030405060708090a0b0c0d0e0f"
                    "0b");
}

TEST_CASE("WasmMemoryAndPrefixedOpsAreEncoded")
{
    WasmModuleBuilder m;
    uint32_t t = m.type(sig({}, {}));
    WasmFunctionBuilder& f = m.addFunction(t, nullptr);

    f.load(WasmOp::i32_load, 2, 8);
    f.store(WasmOp::i64_store, 3, 300);
    f.v128Load(4, 16);
    f.v128Store(4, 0);
    f.prefixed(WasmOp::prefix_misc, WasmOp::i32_trunc_sat_f64_s);
    f.prefixed(WasmOp::prefix_simd, WasmOp::f32x4_add);
    f.laneOp(WasmOp::i32x4_replace_lane, 3);
    uint8_t lanes[16] = {0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23};
    f.shuffle(lanes);
    f.memoryCopy();
    f.memoryFill();
    f.op(WasmOp::f64_add);

    WasmByteWriter w;
    f.finish(w);
    CHECK(hex(w) == "33" "00"
                    "280208"
                    "3703" "ac02"
                    "fd00" "0410"
                    "fd0b" "0400"
                    "fc02"
                    "fde401" // 0xe4 as a LEB128
                    "fd1c03"
                    "fd0d" "00100111021203130414051506160717"
                    "fc0a0000"
                    "fc0b00"
                    "a0"
                    "0b");
}


// ---- modules validated and run by node ----------------------------------------------------------------------------------------------
//
// The modules are written to a directory with a manifest naming each module's imports, calls and expected results; tests/wasm/validate_modules.mjs
// validates every module with the engine's WebAssembly validator (and wabt's when WABT_MODULE names it) and runs them. The expected values are
// stated here, or computed there by a reference written independently of the emitter, so the emitter is not checked against itself.

namespace
{

std::string q(const std::string& s)
{
    return "\"" + s + "\"";
}

std::string val(const char* type, const std::string& value)
{
    return "{\"t\":" + q(type) + ",\"v\":" + q(value) + "}";
}

std::string i32v(int64_t v)
{
    return val("i32", std::to_string(v));
}

std::string i64v(int64_t v)
{
    return val("i64", std::to_string(v));
}

std::string mem(uint32_t at, const std::string& hexBytes)
{
    return "{\"at\":" + std::to_string(at) + ",\"hex\":" + q(hexBytes) + "}";
}

std::string list(const std::vector<std::string>& items)
{
    std::string out = "[";

    for (size_t i = 0; i < items.size(); ++i)
        out += (i ? "," : "") + items[i];

    return out + "]";
}

struct Call
{
    std::string exportName;
    std::vector<std::string> args;
    std::string expect; // a val(), or empty for a function without a result
    bool trap = false;
    std::vector<std::string> memBefore;
    std::vector<std::string> memAfter;
};

std::string callJson(const Call& c)
{
    std::string out = "{\"export\":" + q(c.exportName) + ",\"args\":" + list(c.args);

    if (!c.expect.empty())
        out += ",\"expect\":" + c.expect;

    if (c.trap)
        out += ",\"trap\":true";

    if (!c.memBefore.empty())
        out += ",\"memBefore\":" + list(c.memBefore);

    if (!c.memAfter.empty())
        out += ",\"memAfter\":" + list(c.memAfter);

    return out + "}";
}

std::string callsJson(const std::vector<Call>& calls)
{
    std::vector<std::string> items;

    for (const Call& c : calls)
        items.push_back(callJson(c));

    return "\"calls\":" + list(items);
}

struct NodeSuite
{
    std::filesystem::path dir;
    std::vector<std::string> modules;
    size_t count = 0;

    NodeSuite()
    {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("luau_wasm_builder_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }

    ~NodeSuite()
    {
        std::error_code ec;

        if (const char* keep = getenv("LUAU_WASM_KEEP_MODULES"); keep && *keep)
            printf("wasm modules kept in %s\n", dir.string().c_str());
        else
            std::filesystem::remove_all(dir, ec);
    }

    // `fields` are further members of the module's manifest object
    void add(const std::string& name, const std::vector<uint8_t>& bytes, const std::string& fields = "", bool valid = true)
    {
        std::string file = name + ".wasm";
        std::ofstream out(dir / file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        out.close();

        std::string entry = "{\"name\":" + q(name) + ",\"file\":" + q(file) + ",\"valid\":" + (valid ? "true" : "false");

        if (!fields.empty())
            entry += "," + fields;

        modules.push_back(entry + "}");
        count++;
    }

    // Returns the exit status of the validator; `output` is what it printed
    int run(std::string& output)
    {
        std::string manifest = "{\"memory\":{\"min\":1,\"max\":65536,\"shared\":true},\"table\":{\"initial\":4},\"modules\":[\n";

        for (size_t i = 0; i < modules.size(); ++i)
            manifest += modules[i] + (i + 1 < modules.size() ? ",\n" : "\n");

        manifest += "]}\n";

        std::ofstream(dir / "manifest.json", std::ios::binary) << manifest;

        std::string script = (std::filesystem::path(LUAU_TESTS_SOURCE_DIR) / "wasm" / "validate_modules.mjs").string();
        std::string log = (dir / "validator.log").string();

        std::string version = "node --version > \"" + log + "\" 2>&1";
        std::string command = "node \"" + script + "\" \"" + dir.string() + "\" > \"" + log + "\" 2>&1";

#ifdef _WIN32
        // cmd.exe strips the outer quotes of a command that starts with one
        version = "\"" + version + "\"";
        command = "\"" + command + "\"";
#endif

        if (system(version.c_str()) != 0)
        {
            output = "node is not available: the generated modules need it to be validated (put node on PATH)";
            return -1;
        }

        int status = system(command.c_str());

        std::ifstream in(log, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        output = ss.str();
        return status;
    }
};

// One instruction applied to its operands (the function's parameters); the validator holds the reference result of each by name
struct OpCase
{
    const char* id; // the specification's name with the first '.' written as '_'
    std::vector<WasmValType> params;
    WasmValType result;
    uint8_t opcode;
    uint8_t prefix; // 0 for a single byte opcode
};

#define UN(c, p, r) {#c, {p}, r, WasmOp::c, 0}
#define BIN(c, p, r) {#c, {p, p}, r, WasmOp::c, 0}
#define SAT(c, p, r) {#c, {p}, r, WasmOp::c, WasmOp::prefix_misc}

const std::vector<OpCase>& scalarOps()
{
    static const std::vector<OpCase> ops = {
        UN(i32_eqz, tI32, tI32), BIN(i32_eq, tI32, tI32), BIN(i32_ne, tI32, tI32), BIN(i32_lt_s, tI32, tI32), BIN(i32_lt_u, tI32, tI32),
        BIN(i32_gt_s, tI32, tI32), BIN(i32_gt_u, tI32, tI32), BIN(i32_le_s, tI32, tI32), BIN(i32_le_u, tI32, tI32), BIN(i32_ge_s, tI32, tI32),
        BIN(i32_ge_u, tI32, tI32),
        UN(i64_eqz, tI64, tI32), BIN(i64_eq, tI64, tI32), BIN(i64_ne, tI64, tI32), BIN(i64_lt_s, tI64, tI32), BIN(i64_lt_u, tI64, tI32),
        BIN(i64_gt_s, tI64, tI32), BIN(i64_gt_u, tI64, tI32), BIN(i64_le_s, tI64, tI32), BIN(i64_le_u, tI64, tI32), BIN(i64_ge_s, tI64, tI32),
        BIN(i64_ge_u, tI64, tI32),
        BIN(f32_eq, tF32, tI32), BIN(f32_ne, tF32, tI32), BIN(f32_lt, tF32, tI32), BIN(f32_gt, tF32, tI32), BIN(f32_le, tF32, tI32),
        BIN(f32_ge, tF32, tI32),
        BIN(f64_eq, tF64, tI32), BIN(f64_ne, tF64, tI32), BIN(f64_lt, tF64, tI32), BIN(f64_gt, tF64, tI32), BIN(f64_le, tF64, tI32),
        BIN(f64_ge, tF64, tI32),

        UN(i32_clz, tI32, tI32), UN(i32_ctz, tI32, tI32), UN(i32_popcnt, tI32, tI32), BIN(i32_add, tI32, tI32), BIN(i32_sub, tI32, tI32),
        BIN(i32_mul, tI32, tI32), BIN(i32_div_s, tI32, tI32), BIN(i32_div_u, tI32, tI32), BIN(i32_rem_s, tI32, tI32), BIN(i32_rem_u, tI32, tI32),
        BIN(i32_and, tI32, tI32), BIN(i32_or, tI32, tI32), BIN(i32_xor, tI32, tI32), BIN(i32_shl, tI32, tI32), BIN(i32_shr_s, tI32, tI32),
        BIN(i32_shr_u, tI32, tI32), BIN(i32_rotl, tI32, tI32), BIN(i32_rotr, tI32, tI32),
        UN(i64_clz, tI64, tI64), UN(i64_ctz, tI64, tI64), UN(i64_popcnt, tI64, tI64), BIN(i64_add, tI64, tI64), BIN(i64_sub, tI64, tI64),
        BIN(i64_mul, tI64, tI64), BIN(i64_div_s, tI64, tI64), BIN(i64_div_u, tI64, tI64), BIN(i64_rem_s, tI64, tI64), BIN(i64_rem_u, tI64, tI64),
        BIN(i64_and, tI64, tI64), BIN(i64_or, tI64, tI64), BIN(i64_xor, tI64, tI64), BIN(i64_shl, tI64, tI64), BIN(i64_shr_s, tI64, tI64),
        BIN(i64_shr_u, tI64, tI64), BIN(i64_rotl, tI64, tI64), BIN(i64_rotr, tI64, tI64),
        UN(f32_abs, tF32, tF32), UN(f32_neg, tF32, tF32), UN(f32_ceil, tF32, tF32), UN(f32_floor, tF32, tF32), UN(f32_trunc, tF32, tF32),
        UN(f32_nearest, tF32, tF32), UN(f32_sqrt, tF32, tF32), BIN(f32_add, tF32, tF32), BIN(f32_sub, tF32, tF32), BIN(f32_mul, tF32, tF32),
        BIN(f32_div, tF32, tF32), BIN(f32_min, tF32, tF32), BIN(f32_max, tF32, tF32), BIN(f32_copysign, tF32, tF32),
        UN(f64_abs, tF64, tF64), UN(f64_neg, tF64, tF64), UN(f64_ceil, tF64, tF64), UN(f64_floor, tF64, tF64), UN(f64_trunc, tF64, tF64),
        UN(f64_nearest, tF64, tF64), UN(f64_sqrt, tF64, tF64), BIN(f64_add, tF64, tF64), BIN(f64_sub, tF64, tF64), BIN(f64_mul, tF64, tF64),
        BIN(f64_div, tF64, tF64), BIN(f64_min, tF64, tF64), BIN(f64_max, tF64, tF64), BIN(f64_copysign, tF64, tF64),

        UN(i32_wrap_i64, tI64, tI32), UN(i32_trunc_f32_s, tF32, tI32), UN(i32_trunc_f32_u, tF32, tI32), UN(i32_trunc_f64_s, tF64, tI32),
        UN(i32_trunc_f64_u, tF64, tI32), UN(i64_extend_i32_s, tI32, tI64), UN(i64_extend_i32_u, tI32, tI64), UN(i64_trunc_f32_s, tF32, tI64),
        UN(i64_trunc_f32_u, tF32, tI64), UN(i64_trunc_f64_s, tF64, tI64), UN(i64_trunc_f64_u, tF64, tI64), UN(f32_convert_i32_s, tI32, tF32),
        UN(f32_convert_i32_u, tI32, tF32), UN(f32_convert_i64_s, tI64, tF32), UN(f32_convert_i64_u, tI64, tF32), UN(f32_demote_f64, tF64, tF32),
        UN(f64_convert_i32_s, tI32, tF64), UN(f64_convert_i32_u, tI32, tF64), UN(f64_convert_i64_s, tI64, tF64), UN(f64_convert_i64_u, tI64, tF64),
        UN(f64_promote_f32, tF32, tF64), UN(i32_reinterpret_f32, tF32, tI32), UN(i64_reinterpret_f64, tF64, tI64),
        UN(f32_reinterpret_i32, tI32, tF32), UN(f64_reinterpret_i64, tI64, tF64),
        UN(i32_extend8_s, tI32, tI32), UN(i32_extend16_s, tI32, tI32), UN(i64_extend8_s, tI64, tI64), UN(i64_extend16_s, tI64, tI64),
        UN(i64_extend32_s, tI64, tI64),

        SAT(i32_trunc_sat_f32_s, tF32, tI32), SAT(i32_trunc_sat_f32_u, tF32, tI32), SAT(i32_trunc_sat_f64_s, tF64, tI32),
        SAT(i32_trunc_sat_f64_u, tF64, tI32), SAT(i64_trunc_sat_f32_s, tF32, tI64), SAT(i64_trunc_sat_f32_u, tF32, tI64),
        SAT(i64_trunc_sat_f64_s, tF64, tI64), SAT(i64_trunc_sat_f64_u, tF64, tI64),
    };

    return ops;
}

// "i32_add" -> "i32.add"
std::string specName(const char* id)
{
    std::string name = id;
    name[name.find('_')] = '.';
    return name;
}

std::vector<uint8_t> opModule(const OpCase& c)
{
    WasmModuleBuilder m;
    WasmFuncType t;

    for (WasmValType p : c.params)
        t.params.push_back(p);

    t.results.push_back(c.result);

    WasmFunctionBuilder& f = m.addFunction(m.type(t), "f");

    for (uint32_t i = 0; i < c.params.size(); ++i)
        f.localGet(f.param(i));

    if (c.prefix)
        f.prefixed(c.prefix, c.opcode);
    else
        f.op(c.opcode);

    return m.finish();
}

std::string opFields(const OpCase& c)
{
    std::vector<std::string> params;

    for (WasmValType p : c.params)
        params.push_back(q(typeName(p)));

    return "\"op\":true,\"params\":" + list(params) + ",\"result\":" + q(typeName(c.result));
}

// A v128 instruction: operands in memory at the pointer parameter (16 bytes each), the result 48 bytes after it
enum class VecShape
{
    Unary,
    Binary,
    Ternary,
    Splat,
    Extract,
    Replace,
    AnyTrue,
    Shuffle,
};

struct VecCase
{
    const char* id;
    uint8_t subop;
    VecShape shape;
    int lane;
    WasmValType scalar;
};

#define VUN(c) {#c, WasmOp::c, VecShape::Unary, -1, tI32}
#define VBIN(c) {#c, WasmOp::c, VecShape::Binary, -1, tI32}

const std::vector<VecCase>& vectorOps()
{
    static const std::vector<VecCase> ops = {
        VUN(f32x4_abs), VUN(f32x4_neg), VUN(f32x4_sqrt), VUN(f32x4_ceil), VUN(f32x4_floor), VUN(f32x4_trunc), VUN(f32x4_nearest), VUN(v128_not),
        VBIN(f32x4_add), VBIN(f32x4_sub), VBIN(f32x4_mul), VBIN(f32x4_div), VBIN(f32x4_min), VBIN(f32x4_max), VBIN(f32x4_pmin), VBIN(f32x4_pmax),
        VBIN(f32x4_eq), VBIN(f32x4_ne), VBIN(f32x4_lt), VBIN(f32x4_gt), VBIN(f32x4_le), VBIN(f32x4_ge), VBIN(v128_and), VBIN(v128_andnot),
        VBIN(v128_or), VBIN(v128_xor), VBIN(i32x4_add), VBIN(i32x4_sub), VBIN(i32x4_mul),
        {"v128_bitselect", WasmOp::v128_bitselect, VecShape::Ternary, -1, tI32},
        {"v128_any_true", WasmOp::v128_any_true, VecShape::AnyTrue, -1, tI32},
        {"i32x4_splat", WasmOp::i32x4_splat, VecShape::Splat, -1, tI32},
        {"f32x4_splat", WasmOp::f32x4_splat, VecShape::Splat, -1, tF32},
        {"i32x4_extract_lane", WasmOp::i32x4_extract_lane, VecShape::Extract, 0, tI32},
        {"i32x4_extract_lane", WasmOp::i32x4_extract_lane, VecShape::Extract, 3, tI32},
        {"f32x4_extract_lane", WasmOp::f32x4_extract_lane, VecShape::Extract, 1, tF32},
        {"f32x4_extract_lane", WasmOp::f32x4_extract_lane, VecShape::Extract, 3, tF32},
        {"i32x4_replace_lane", WasmOp::i32x4_replace_lane, VecShape::Replace, 0, tI32},
        {"i32x4_replace_lane", WasmOp::i32x4_replace_lane, VecShape::Replace, 3, tI32},
        {"f32x4_replace_lane", WasmOp::f32x4_replace_lane, VecShape::Replace, 2, tF32},
        {"f32x4_replace_lane", WasmOp::f32x4_replace_lane, VecShape::Replace, 3, tF32},
        {"i8x16_shuffle", WasmOp::i8x16_shuffle, VecShape::Shuffle, 0, tI32},
        {"i8x16_shuffle", WasmOp::i8x16_shuffle, VecShape::Shuffle, 1, tI32},
    };

    return ops;
}

const uint8_t kShuffles[2][16] = {
    {0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23},
    {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19},
};

std::vector<uint8_t> vecModule(const VecCase& c)
{
    WasmModuleBuilder m;
    m.importSharedMemory(1, 65536);

    WasmFuncType t;
    t.params.push_back(tI32);

    if (c.shape == VecShape::Splat || c.shape == VecShape::Replace)
        t.params.push_back(c.scalar);

    if (c.shape == VecShape::Extract)
        t.results.push_back(c.scalar);
    else if (c.shape == VecShape::AnyTrue)
        t.results.push_back(tI32);

    WasmFunctionBuilder& f = m.addFunction(m.type(t), "f");
    uint32_t ptr = f.param(0);
    bool storesVector = c.shape != VecShape::Extract && c.shape != VecShape::AnyTrue;

    if (storesVector)
        f.localGet(ptr); // the store's address

    int loads = 0;

    switch (c.shape)
    {
    case VecShape::Unary:
    case VecShape::Extract:
    case VecShape::Replace:
    case VecShape::AnyTrue:
        loads = 1;
        break;
    case VecShape::Binary:
    case VecShape::Shuffle:
        loads = 2;
        break;
    case VecShape::Ternary:
        loads = 3;
        break;
    case VecShape::Splat:
        loads = 0;
        break;
    }

    for (int i = 0; i < loads; ++i)
    {
        f.localGet(ptr);
        f.v128Load(4, uint32_t(i) * 16);
    }

    if (c.shape == VecShape::Splat || c.shape == VecShape::Replace)
        f.localGet(f.param(1));

    switch (c.shape)
    {
    case VecShape::Extract:
    case VecShape::Replace:
        f.laneOp(c.subop, uint8_t(c.lane));
        break;
    case VecShape::Shuffle:
        f.shuffle(kShuffles[c.lane]);
        break;
    default:
        f.prefixed(WasmOp::prefix_simd, c.subop);
        break;
    }

    if (storesVector)
        f.v128Store(4, 48);

    return m.finish();
}

} // namespace

TEST_CASE("WasmInstructionsValidateAndRunInNode")
{
    NodeSuite suite;

    for (const OpCase& c : scalarOps())
        suite.add(specName(c.id), opModule(c), opFields(c));

    for (const VecCase& c : vectorOps())
    {
        std::string name = specName(c.id) + (c.shape == VecShape::Extract || c.shape == VecShape::Replace || c.shape == VecShape::Shuffle
                                                 ? "." + std::to_string(c.lane)
                                                 : "");
        std::string shape;

        switch (c.shape)
        {
        case VecShape::Unary:
            shape = "unary";
            break;
        case VecShape::Binary:
            shape = "binary";
            break;
        case VecShape::Ternary:
            shape = "ternary";
            break;
        case VecShape::Splat:
            shape = "splat";
            break;
        case VecShape::Extract:
            shape = "extract";
            break;
        case VecShape::Replace:
            shape = "replace";
            break;
        case VecShape::AnyTrue:
            shape = "any_true";
            break;
        case VecShape::Shuffle:
            shape = "shuffle";
            break;
        }

        std::string fields = "\"ref\":" + q(specName(c.id)) + ",\"shape\":" + q(shape) + ",\"scalar\":" + q(typeName(c.scalar));

        if (c.shape == VecShape::Extract || c.shape == VecShape::Replace)
            fields += ",\"lane\":" + std::to_string(c.lane);

        if (c.shape == VecShape::Shuffle)
        {
            std::vector<std::string> lanes;

            for (int i = 0; i < 16; ++i)
                lanes.push_back(std::to_string(kShuffles[c.lane][i]));

            fields += ",\"shuffle\":" + list(lanes);
        }

        suite.add(name, vecModule(c), fields);
    }

    std::string output;
    int status = suite.run(output);
    CHECK_MESSAGE(status == 0, output);
    MESSAGE(suite.count, " instruction modules: ", output);
}

TEST_CASE("WasmModulesValidateAndRunInNode")
{
    NodeSuite suite;

    // an empty module
    {
        WasmModuleBuilder m;
        suite.add("empty", m.finish());
    }

    // a parameter returned
    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32, tI32}, {tI32})), "f");
        f.localGet(f.param(1));
        suite.add("return_second_param", m.finish(), callsJson({{"f", {i32v(3), i32v(9)}, i32v(9)}}));
    }

    // arithmetic over every number type
    {
        WasmModuleBuilder m;

        WasmFunctionBuilder& fa = m.addFunction(m.type(sig({tF64, tF64}, {tF64})), "mulAdd");
        fa.localGet(0);
        fa.localGet(1);
        fa.op(WasmOp::f64_mul);
        fa.f64Const(1.5);
        fa.op(WasmOp::f64_add);

        WasmFunctionBuilder& fb = m.addFunction(m.type(sig({tF32, tF32}, {tF32})), "f32Mix");
        fb.localGet(0);
        fb.localGet(1);
        fb.f32Const(0.5f);
        fb.op(WasmOp::f32_mul);
        fb.op(WasmOp::f32_add);

        WasmFunctionBuilder& fc = m.addFunction(m.type(sig({tI64, tI64}, {tI64})), "i64MulSub1");
        fc.localGet(0);
        fc.localGet(1);
        fc.op(WasmOp::i64_mul);
        fc.i64Const(1);
        fc.op(WasmOp::i64_sub);

        suite.add("arith", m.finish(),
            callsJson({
                {"mulAdd", {val("f64", "2"), val("f64", "3")}, val("f64", "7.5")},
                {"f32Mix", {val("f32", "1"), val("f32", "4")}, val("f32", "3")},
                {"i64MulSub1", {i64v(3), i64v(4)}, i64v(11)},
                {"i64MulSub1", {val("i64", "1099511627776"), i64v(2)}, i64v(2199023255551)},
            }));
    }

    // a loop and a br_table dispatch: sum over i < n of ((i & 3) + 1)
    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {tI32})), "f");
        uint32_t n = f.param(0);
        uint32_t acc = f.takeLocal(tI32);
        uint32_t i = f.takeLocal(tI32);

        auto addConst = [&](uint32_t k)
        {
            f.localGet(acc);
            f.i32Const(int32_t(k));
            f.op(WasmOp::i32_add);
            f.localSet(acc);
        };

        f.block(); // exit
        f.loop();  // top
        f.localGet(i);
        f.localGet(n);
        f.op(WasmOp::i32_ge_s);
        f.brIf(1); // exit

        f.block(); // join
        f.block(); // case 3
        f.block(); // case 2
        f.block(); // case 1
        f.block(); // case 0
        f.localGet(i);
        f.i32Const(3);
        f.op(WasmOp::i32_and);
        f.brTable({0, 1, 2, 3}, 3);
        f.end();
        addConst(1);
        f.br(3); // join
        f.end();
        addConst(2);
        f.br(2); // join
        f.end();
        addConst(3);
        f.br(1); // join
        f.end();
        addConst(4);
        f.end(); // join

        f.localGet(i);
        f.i32Const(1);
        f.op(WasmOp::i32_add);
        f.localSet(i);
        f.br(0); // top
        f.end();
        f.end();
        f.localGet(acc);

        suite.add("loop_br_table", m.finish(),
            callsJson({
                {"f", {i32v(0)}, i32v(0)},
                {"f", {i32v(1)}, i32v(1)},
                {"f", {i32v(4)}, i32v(10)},
                {"f", {i32v(10)}, i32v(23)},
                {"f", {i32v(101)}, i32v(251)},
                {"f", {i32v(-5)}, i32v(0)},
            }));
    }

    // imported shared memory (max 65536 pages), imported table and imported functions
    {
        WasmModuleBuilder m;
        uint32_t tAdd3 = m.type(sig({tI32, tI32, tI32}, {tI32}));
        uint32_t tMul2 = m.type(sig({tI32, tI32}, {tI32}));
        uint32_t tF = m.type(sig({tI32}, {tI32}));

        m.importSharedMemory(1, 65536);
        m.importTable(4);
        uint32_t add3 = m.importFunc("h", "add3", tAdd3);
        uint32_t mul2 = m.importFunc("h", "mul2", tMul2);

        WasmFunctionBuilder& f = m.addFunction(tF, "f");
        uint32_t p = f.param(0);
        uint32_t r = f.takeLocal(tI32);
        f.localGet(p);
        f.i32Const(40);
        f.store(WasmOp::i32_store, 2, 0);
        f.localGet(p); // the address of the second store
        f.i32Const(4);
        f.op(WasmOp::i32_add);
        f.localGet(p);
        f.load(WasmOp::i32_load, 2, 0);
        f.i32Const(2);
        f.i32Const(3);
        f.call(add3);
        f.localTee(r);
        f.store(WasmOp::i32_store, 2, 0);
        f.localGet(r);

        WasmFunctionBuilder& g = m.addFunction(tMul2, "g");
        g.localGet(0);
        g.localGet(1);
        g.call(mul2);

        suite.add("imports", m.finish(),
            "\"hosts\":{\"add3\":\"add3\",\"mul2\":\"mul2\"}," +
                callsJson({
                    {"f", {i32v(16)}, i32v(45), false, {}, {mem(16, "28000000" "2d000000")}},
                    {"g", {i32v(6), i32v(7)}, i32v(42)},
                }));
    }

    // call_indirect through the imported table, filled by another module
    {
        WasmModuleBuilder callee;
        uint32_t tF = callee.type(sig({tI32}, {tI32}));

        WasmFunctionBuilder& inc = callee.addFunction(tF, "inc");
        inc.localGet(0);
        inc.i32Const(1);
        inc.op(WasmOp::i32_add);

        WasmFunctionBuilder& dbl = callee.addFunction(tF, "dbl");
        dbl.localGet(0);
        dbl.i32Const(2);
        dbl.op(WasmOp::i32_mul);

        suite.add("table_callee", callee.finish(), "\"slots\":[{\"slot\":0,\"export\":\"inc\"},{\"slot\":1,\"export\":\"dbl\"}]");

        WasmModuleBuilder caller;
        caller.importTable(4);
        uint32_t tFc = caller.type(sig({tI32}, {tI32}));
        WasmFunctionBuilder& dispatch = caller.addFunction(caller.type(sig({tI32, tI32}, {tI32})), "dispatch");
        dispatch.localGet(1);
        dispatch.localGet(0);
        dispatch.callIndirect(tFc, 0);

        suite.add("call_indirect", caller.finish(),
            callsJson({
                {"dispatch", {i32v(0), i32v(5)}, i32v(6)},
                {"dispatch", {i32v(1), i32v(5)}, i32v(10)},
                {"dispatch", {i32v(2), i32v(5)}, "", true},  // an empty slot
                {"dispatch", {i32v(9), i32v(5)}, "", true},  // out of bounds
            }));
    }

    // calls inside the module: a forward call over a function import, and recursion
    {
        WasmModuleBuilder m;
        uint32_t tI = m.type(sig({tI32}, {tI32}));
        uint32_t neg = m.importFunc("h", "neg", tI);

        WasmFunctionBuilder& f = m.addFunction(tI, "f");
        f.localGet(0);
        f.call(neg);
        f.call(f.index() + 1); // helper, added next

        WasmFunctionBuilder& helper = m.addFunction(tI, "helper");
        helper.localGet(0);
        helper.i32Const(2);
        helper.op(WasmOp::i32_mul);

        WasmFunctionBuilder& fib = m.addFunction(tI, "fib");
        fib.localGet(0);
        fib.i32Const(2);
        fib.op(WasmOp::i32_lt_s);
        fib.if_(tI32);
        fib.localGet(0);
        fib.else_();
        fib.localGet(0);
        fib.i32Const(1);
        fib.op(WasmOp::i32_sub);
        fib.call(fib.index());
        fib.localGet(0);
        fib.i32Const(2);
        fib.op(WasmOp::i32_sub);
        fib.call(fib.index());
        fib.op(WasmOp::i32_add);
        fib.end();

        suite.add("calls", m.finish(),
            "\"hosts\":{\"neg\":\"neg\"}," +
                callsJson({
                    {"f", {i32v(3)}, i32v(-6)},
                    {"helper", {i32v(21)}, i32v(42)},
                    {"fib", {i32v(10)}, i32v(55)},
                    {"fib", {i32v(15)}, i32v(610)},
                }));
    }

    // locals of every type, a freed local reused
    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {tF64})), "f");
        uint32_t l1 = f.takeLocal(tF64);
        uint32_t l2 = f.takeLocal(tI32);
        uint32_t l3 = f.takeLocal(tI64);
        uint32_t l4 = f.takeLocal(tF32);

        f.localGet(0);
        f.op(WasmOp::f64_convert_i32_s);
        f.localSet(l1);

        f.freeLocal(l2);
        uint32_t reused = f.takeLocal(tI32);
        CHECK(reused == l2);

        f.localGet(0);
        f.i32Const(3);
        f.op(WasmOp::i32_mul);
        f.localSet(reused);
        f.localGet(reused);
        f.op(WasmOp::i64_extend_i32_s);
        f.localSet(l3);
        f.f32Const(1.5f);
        f.localSet(l4);

        f.localGet(l1);
        f.localGet(l3);
        f.op(WasmOp::f64_convert_i64_s);
        f.op(WasmOp::f64_add);
        f.localGet(l4);
        f.op(WasmOp::f64_promote_f32);
        f.op(WasmOp::f64_add);

        suite.add("locals", m.finish(),
            callsJson({
                {"f", {i32v(4)}, val("f64", "17.5")},
                {"f", {i32v(-2)}, val("f64", "-6.5")},
            }));
    }

    // constants
    {
        WasmModuleBuilder m;
        std::vector<Call> calls;
        int n = 0;

        auto add = [&](WasmValType type, const std::string& expect, auto&& emit)
        {
            std::string name = "c" + std::to_string(n++);
            WasmFunctionBuilder& f = m.addFunction(m.type(sig({}, {type})), name.c_str());
            emit(f);
            calls.push_back({name, {}, val(typeName(type), expect)});
        };

        for (int32_t v : {0, 1, 63, 64, 127, 128, -1, -64, -65, -128, -129, 8191, 8192, -8192, -8193, INT32_MAX, INT32_MIN})
            add(tI32, std::to_string(v), [&](WasmFunctionBuilder& f) { f.i32Const(v); });

        for (int64_t v : {int64_t(0), int64_t(-1), int64_t(63), int64_t(64), int64_t(-64), int64_t(-65), int64_t(4294967296), int64_t(-4294967297),
                 int64_t(0x123456789abcdefLL), INT64_MAX, INT64_MIN})
            add(tI64, std::to_string(v), [&](WasmFunctionBuilder& f) { f.i64Const(v); });

        add(tF32, "1.5", [](WasmFunctionBuilder& f) { f.f32Const(1.5f); });
        add(tF32, "-0", [](WasmFunctionBuilder& f) { f.f32Const(-0.0f); });
        add(tF32, "1e-45", [](WasmFunctionBuilder& f) { f.f32Const(1e-45f); });
        add(tF32, "3.4028235e38", [](WasmFunctionBuilder& f) { f.f32Const(3.4028235e38f); });
        add(tF32, "inf", [](WasmFunctionBuilder& f) { f.f32Const(std::numeric_limits<float>::infinity()); });
        add(tF64, "3.141592653589793", [](WasmFunctionBuilder& f) { f.f64Const(3.141592653589793); });
        add(tF64, "-0", [](WasmFunctionBuilder& f) { f.f64Const(-0.0); });
        add(tF64, "5e-324", [](WasmFunctionBuilder& f) { f.f64Const(5e-324); });
        add(tF64, "1.7976931348623157e308", [](WasmFunctionBuilder& f) { f.f64Const(1.7976931348623157e308); });
        add(tF64, "-inf", [](WasmFunctionBuilder& f) { f.f64Const(-std::numeric_limits<double>::infinity()); });

        suite.add("constants", m.finish(), callsJson(calls));
    }

    // v128 constant and the lane-masked tag trick of the lowering
    {
        WasmModuleBuilder m;
        m.importSharedMemory(1, 65536);

        uint8_t bytes[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {})), "f");
        f.localGet(0);
        f.v128Const(bytes);
        f.v128Store(4, 0);

        // the tag lane (lane 3) of a loaded value replaced: i32x4.replace_lane 3
        WasmFunctionBuilder& g = m.addFunction(m.type(sig({tI32}, {})), "g");
        g.localGet(0);
        g.localGet(0);
        g.v128Load(4, 0);
        g.i32Const(7);
        g.laneOp(WasmOp::i32x4_replace_lane, 3);
        g.v128Store(4, 16);

        suite.add("v128_const", m.finish(),
            callsJson({
                {"f", {i32v(3072)}, "", false, {}, {mem(3072, "000102030405060708090a0b0c0d0e0f")}},
                {"g", {i32v(3072)}, "", false, {}, {mem(3088, "000102030405060708090a0b07000000")}},
            }));
    }

    // block, loop and if with results, select, br_if carrying a value
    {
        WasmModuleBuilder m;
        uint32_t tSel = m.type(sig({tI32, tI32, tI32}, {tI32}));

        WasmFunctionBuilder& f = m.addFunction(tSel, "ifElse");
        f.localGet(0);
        f.if_(tI32);
        f.localGet(1);
        f.else_();
        f.localGet(2);
        f.end();

        WasmFunctionBuilder& g = m.addFunction(tSel, "select");
        g.localGet(1);
        g.localGet(2);
        g.localGet(0);
        g.select();

        WasmFunctionBuilder& h = m.addFunction(m.type(sig({tI32}, {tI32})), "orNinetyNine");
        h.block(tI32);
        h.localGet(0);
        h.localGet(0);
        h.brIf(0);
        h.drop();
        h.i32Const(99);
        h.end();

        WasmFunctionBuilder& u = m.addFunction(m.type(sig({}, {tI32})), "trap");
        u.unreachable();

        suite.add("results", m.finish(),
            callsJson({
                {"ifElse", {i32v(1), i32v(10), i32v(20)}, i32v(10)},
                {"ifElse", {i32v(0), i32v(10), i32v(20)}, i32v(20)},
                {"select", {i32v(1), i32v(10), i32v(20)}, i32v(10)},
                {"select", {i32v(0), i32v(10), i32v(20)}, i32v(20)},
                {"orNinetyNine", {i32v(5)}, i32v(5)},
                {"orNinetyNine", {i32v(0)}, i32v(99)},
                {"trap", {}, "", true},
            }));
    }

    // memory.fill and memory.copy
    {
        WasmModuleBuilder m;
        m.importSharedMemory(1, 65536);

        WasmFunctionBuilder& f = m.addFunction(m.type(sig({}, {})), "f");
        f.i32Const(1024);
        f.i32Const(0xab);
        f.i32Const(4);
        f.memoryFill();
        f.i32Const(1040);
        f.i32Const(1024);
        f.i32Const(4);
        f.memoryCopy();

        suite.add("bulk_memory", m.finish(),
            callsJson({{"f", {}, "", false, {mem(1024, "0000000000000000"), mem(1040, "0000000000000000")},
                {mem(1024, "abababab00000000"), mem(1040, "abababab00000000")}}}));
    }

    // every load and store width
    {
        WasmModuleBuilder m;
        m.importSharedMemory(1, 65536);
        uint32_t tLoad32 = m.type(sig({}, {tI32}));
        uint32_t tLoad64 = m.type(sig({}, {tI64}));

        std::vector<Call> calls;

        auto load = [&](const char* name, WasmValType type, uint8_t opcode, uint32_t align, uint32_t at, const std::string& expect)
        {
            WasmFunctionBuilder& f = m.addFunction(type == tI32 ? tLoad32 : type == tI64 ? tLoad64 : m.type(sig({}, {type})), name);
            f.i32Const(0);
            f.load(opcode, align, at);
            calls.push_back({name, {}, val(typeName(type), expect), false, {}, {}});
        };

        // 2048: 80 ff 00 00 01 02 03 80, 2056: f64 1.5, 2064: f32 0.5
        load("i32_load", tI32, WasmOp::i32_load, 2, 2048, "65408");
        load("i32_load8_s", tI32, WasmOp::i32_load8_s, 0, 2048, "-128");
        load("i32_load8_u", tI32, WasmOp::i32_load8_u, 0, 2048, "128");
        load("i32_load16_s", tI32, WasmOp::i32_load16_s, 1, 2048, "-128");
        load("i32_load16_u", tI32, WasmOp::i32_load16_u, 1, 2048, "65408");
        load("i64_load", tI64, WasmOp::i64_load, 3, 2048, "-9222525408606355584");
        load("i64_load8_s", tI64, WasmOp::i64_load8_s, 0, 2055, "-128");
        load("i64_load8_u", tI64, WasmOp::i64_load8_u, 0, 2055, "128");
        load("i64_load16_s", tI64, WasmOp::i64_load16_s, 1, 2054, "-32765");
        load("i64_load16_u", tI64, WasmOp::i64_load16_u, 1, 2054, "32771");
        load("i64_load32_s", tI64, WasmOp::i64_load32_s, 2, 2052, "-2147286527");
        load("i64_load32_u", tI64, WasmOp::i64_load32_u, 2, 2052, "2147680769");
        load("f32_load", tF32, WasmOp::f32_load, 2, 2064, "0.5");
        load("f64_load", tF64, WasmOp::f64_load, 3, 2056, "1.5");

        // the first call of the module sets the memory the loads read
        calls[0].memBefore = {mem(2048, "80ff000001020380"), mem(2056, "000000000000f83f"), mem(2064, "0000003f")};

        WasmFunctionBuilder& s = m.addFunction(m.type(sig({}, {})), "stores");
        auto at = [&](int32_t address)
        {
            s.i32Const(address);
        };
        at(2100);
        s.i32Const(0x11223344);
        s.store(WasmOp::i32_store8, 0, 0);
        at(2104);
        s.i32Const(0x11223344);
        s.store(WasmOp::i32_store16, 1, 0);
        at(2108);
        s.i64Const(0x0102030405060708LL);
        s.store(WasmOp::i64_store, 3, 0);
        at(2116);
        s.i64Const(0x0102030405060708LL);
        s.store(WasmOp::i64_store32, 2, 0);
        at(2120);
        s.i64Const(0x0102030405060708LL);
        s.store(WasmOp::i64_store8, 0, 0);
        at(2122);
        s.i64Const(0x0102030405060708LL);
        s.store(WasmOp::i64_store16, 1, 0);
        at(2128);
        s.f32Const(0.5f);
        s.store(WasmOp::f32_store, 2, 0);
        at(2136);
        s.f64Const(1.5);
        s.store(WasmOp::f64_store, 3, 0);
        at(2140);
        s.i32Const(0x11223344);
        s.store(WasmOp::i32_store, 2, 4); // offset immediate: stored at 2144

        calls.push_back({"stores", {}, "", false, {mem(2100, "00000000000000000000000000000000000000000000000000000000000000000000000000000000")},
            {mem(2100, "44"), mem(2104, "4433"), mem(2108, "0807060504030201"), mem(2116, "08070605"), mem(2120, "08"), mem(2122, "0807"),
                mem(2128, "0000003f"), mem(2136, "000000000000f83f"), mem(2144, "44332211")}});

        suite.add("memory_ops", m.finish(), callsJson(calls));
    }

    // modules that must be rejected: the validators are not vacuous
    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tF64, tF64}, {tF64})), "f");
        f.localGet(0);
        f.localGet(1);
        f.op(WasmOp::i32_add); // operands are f64
        suite.add("invalid_operand_type", m.finish(), "", false);
    }

    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {tI32})), "f");
        f.localGet(0);
        f.call(99); // no such function
        suite.add("invalid_function_index", m.finish(), "", false);
    }

    {
        WasmModuleBuilder m;
        m.addFunction(m.type(sig({}, {tI32})), "f"); // returns nothing
        suite.add("invalid_missing_result", m.finish(), "", false);
    }

    {
        WasmModuleBuilder m;
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {tI32})), "f");
        f.localGet(0);
        std::vector<uint8_t> bytes = m.finish();
        bytes.pop_back(); // the module's last byte
        suite.add("invalid_truncated", bytes, "", false);
    }

    {
        WasmModuleBuilder m;
        m.importSharedMemory(1, 65536);
        WasmFunctionBuilder& f = m.addFunction(m.type(sig({tI32}, {tI32})), "f");
        f.localGet(0);
        f.load(WasmOp::i32_load, 3, 0); // alignment 8 for a 4 byte load
        suite.add("invalid_alignment", m.finish(), "", false);
    }

    std::string output;
    int status = suite.run(output);
    CHECK_MESSAGE(status == 0, output);
    MESSAGE(suite.count, " modules: ", output);
}

TEST_SUITE_END();
