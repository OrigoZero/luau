// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
//
// Validates and runs the WebAssembly modules tests/WasmBuilder.test.cpp emits.
//
//   node validate_modules.mjs <directory holding manifest.json and the .wasm files>
//
// Every module is checked by the engine's validator (WebAssembly.validate and new WebAssembly.Module); when the environment names
// a wabt package (WABT_MODULE=<path of the wabt npm package>) it is also checked by wabt's validator. A module the manifest lists
// as valid is then instantiated against a shared memory and a function table, as the code tier's host does, and its calls are run:
// each call states its expected results, an instruction module's results are computed here by a reference written independently
// of the emitter.
//
// Exit status: 0 when every check passed, 1 otherwise. The failures and the count of checks run are printed.

import fs from "node:fs";
import path from "node:path";
import { createRequire } from "node:module";
import { pathToFileURL } from "node:url";

const dir = process.argv[2];
if (!dir) {
  console.error("usage: node validate_modules.mjs <directory>");
  process.exit(2);
}

const manifest = JSON.parse(fs.readFileSync(path.join(dir, "manifest.json"), "utf8"));

let wabt = null;
if (process.env.WABT_MODULE) {
  const require = createRequire(pathToFileURL(path.join(process.env.WABT_MODULE, "x.js")));
  wabt = await require(process.env.WABT_MODULE)();
}

let checks = 0;
const failures = [];
const fail = (where, what) => failures.push(`${where}: ${what}`);
const check = (where, ok, what) => {
  checks++;
  if (!ok) fail(where, what());
};

// ---- reference semantics -------------------------------------------------------------------------------------------------------

const TRAP = Symbol("trap");
const SKIP = Symbol("skip");
const MIN32 = -2147483648;
const MAX64 = (1n << 63n) - 1n;
const MIN64 = -(1n << 63n);
const i64 = (x) => BigInt.asIntN(64, x);
const u64 = (x) => BigInt.asUintN(64, x);
const u32 = (x) => x >>> 0;
const f32 = Math.fround;
const bitlen = (x) => (x === 0n ? 0 : x.toString(2).length);

function rne(x) {
  if (!Number.isFinite(x) || x === 0) return x;
  if (Math.abs(x - Math.trunc(x)) === 0.5) return 2 * Math.round(x / 2);
  return Math.round(x);
}
const popcnt32 = (x) => {
  let n = 0;
  for (x >>>= 0; x; x &= x - 1) n++;
  return n;
};
const sign = (x) => (Object.is(x, -0) || x < 0 ? -1 : 1);
const copysign = (a, b) => (Number.isNaN(b) ? SKIP : sign(b) < 0 ? -Math.abs(a) : Math.abs(a));
const minf = (a, b) => (Number.isNaN(a) || Number.isNaN(b) ? NaN : Math.min(a, b));
const maxf = (a, b) => (Number.isNaN(a) || Number.isNaN(b) ? NaN : Math.max(a, b));

// i64 -> f32 rounded once (to nearest, ties to even), not through a double
function i64ToF32(v) {
  const neg = v < 0n;
  let m = neg ? -v : v;
  const bits = bitlen(m);
  if (bits > 24) {
    const shift = BigInt(bits - 24);
    let q = m >> shift;
    const rem = m & ((1n << shift) - 1n);
    const half = 1n << (shift - 1n);
    if (rem > half || (rem === half && (q & 1n))) q++;
    m = q << shift;
  }
  const r = f32(Number(m));
  return neg ? -r : r;
}

const f32bits = (x) => {
  const dv = new DataView(new ArrayBuffer(4));
  dv.setFloat32(0, x, true);
  return dv.getInt32(0, true);
};
const bitsF32 = (x) => {
  const dv = new DataView(new ArrayBuffer(4));
  dv.setInt32(0, x, true);
  return dv.getFloat32(0, true);
};
const f64bits = (x) => {
  const dv = new DataView(new ArrayBuffer(8));
  dv.setFloat64(0, x, true);
  return dv.getBigInt64(0, true);
};
const bitsF64 = (x) => {
  const dv = new DataView(new ArrayBuffer(8));
  dv.setBigInt64(0, x, true);
  return dv.getFloat64(0, true);
};

function truncToInt(x, lo, hi) {
  if (Number.isNaN(x) || !Number.isFinite(x)) return TRAP;
  const t = BigInt(Math.trunc(x));
  return t < lo || t > hi ? TRAP : t;
}
function truncSat(x, lo, hi) {
  if (Number.isNaN(x)) return 0n;
  if (x === Infinity) return hi;
  if (x === -Infinity) return lo;
  const t = BigInt(Math.trunc(x));
  return t < lo ? lo : t > hi ? hi : t;
}

const REF = {};
const def = (names, fn) => {
  for (const n of names.split(" ")) REF[n] = fn;
};

// i32
def("i32.add", (a, b) => (a + b) | 0);
def("i32.sub", (a, b) => (a - b) | 0);
def("i32.mul", (a, b) => Math.imul(a, b));
def("i32.div_s", (a, b) => (b === 0 || (a === MIN32 && b === -1) ? TRAP : Math.trunc(a / b) | 0));
def("i32.div_u", (a, b) => (b === 0 ? TRAP : Math.trunc(u32(a) / u32(b)) | 0));
def("i32.rem_s", (a, b) => (b === 0 ? TRAP : (a % b) | 0));
def("i32.rem_u", (a, b) => (b === 0 ? TRAP : (u32(a) % u32(b)) | 0));
def("i32.and", (a, b) => a & b);
def("i32.or", (a, b) => a | b);
def("i32.xor", (a, b) => a ^ b);
def("i32.shl", (a, b) => a << b);
def("i32.shr_s", (a, b) => a >> b);
def("i32.shr_u", (a, b) => (a >>> b) | 0);
def("i32.rotl", (a, b) => ((a << (b & 31)) | (a >>> (32 - (b & 31)))) | 0);
def("i32.rotr", (a, b) => ((a >>> (b & 31)) | (a << (32 - (b & 31)))) | 0);
def("i32.clz", (a) => Math.clz32(a));
def("i32.ctz", (a) => (a === 0 ? 32 : 31 - Math.clz32(a & -a)));
def("i32.popcnt", popcnt32);
def("i32.eqz", (a) => +(a === 0));
def("i32.eq", (a, b) => +(a === b));
def("i32.ne", (a, b) => +(a !== b));
def("i32.lt_s", (a, b) => +(a < b));
def("i32.lt_u", (a, b) => +(u32(a) < u32(b)));
def("i32.gt_s", (a, b) => +(a > b));
def("i32.gt_u", (a, b) => +(u32(a) > u32(b)));
def("i32.le_s", (a, b) => +(a <= b));
def("i32.le_u", (a, b) => +(u32(a) <= u32(b)));
def("i32.ge_s", (a, b) => +(a >= b));
def("i32.ge_u", (a, b) => +(u32(a) >= u32(b)));
def("i32.extend8_s", (a) => (a << 24) >> 24);
def("i32.extend16_s", (a) => (a << 16) >> 16);

// i64
def("i64.add", (a, b) => i64(a + b));
def("i64.sub", (a, b) => i64(a - b));
def("i64.mul", (a, b) => i64(a * b));
def("i64.div_s", (a, b) => (b === 0n || (a === MIN64 && b === -1n) ? TRAP : a / b));
def("i64.div_u", (a, b) => (b === 0n ? TRAP : i64(u64(a) / u64(b))));
def("i64.rem_s", (a, b) => (b === 0n ? TRAP : a % b));
def("i64.rem_u", (a, b) => (b === 0n ? TRAP : i64(u64(a) % u64(b))));
def("i64.and", (a, b) => a & b);
def("i64.or", (a, b) => a | b);
def("i64.xor", (a, b) => a ^ b);
def("i64.shl", (a, b) => i64(a << (b & 63n)));
def("i64.shr_s", (a, b) => a >> (b & 63n));
def("i64.shr_u", (a, b) => i64(u64(a) >> (b & 63n)));
def("i64.rotl", (a, b) => {
  const n = b & 63n, u = u64(a);
  return i64((u << n) | (u >> (64n - n)));
});
def("i64.rotr", (a, b) => {
  const n = b & 63n, u = u64(a);
  return i64((u >> n) | (u << (64n - n)));
});
def("i64.clz", (a) => BigInt(64 - bitlen(u64(a))));
def("i64.ctz", (a) => (a === 0n ? 64n : BigInt(bitlen(u64(a) & -u64(a) & ((1n << 64n) - 1n)) - 1)));
def("i64.popcnt", (a) => BigInt(u64(a).toString(2).replace(/0/g, "").length));
def("i64.eqz", (a) => +(a === 0n));
def("i64.eq", (a, b) => +(a === b));
def("i64.ne", (a, b) => +(a !== b));
def("i64.lt_s", (a, b) => +(a < b));
def("i64.lt_u", (a, b) => +(u64(a) < u64(b)));
def("i64.gt_s", (a, b) => +(a > b));
def("i64.gt_u", (a, b) => +(u64(a) > u64(b)));
def("i64.le_s", (a, b) => +(a <= b));
def("i64.le_u", (a, b) => +(u64(a) <= u64(b)));
def("i64.ge_s", (a, b) => +(a >= b));
def("i64.ge_u", (a, b) => +(u64(a) >= u64(b)));
def("i64.extend8_s", (a) => BigInt.asIntN(8, a));
def("i64.extend16_s", (a) => BigInt.asIntN(16, a));
def("i64.extend32_s", (a) => BigInt.asIntN(32, a));

// f32 and f64: the same operations, rounded to the type
for (const [t, r] of [["f32", f32], ["f64", (x) => x]]) {
  def(`${t}.add`, (a, b) => r(a + b));
  def(`${t}.sub`, (a, b) => r(a - b));
  def(`${t}.mul`, (a, b) => r(a * b));
  def(`${t}.div`, (a, b) => r(a / b));
  def(`${t}.min`, minf);
  def(`${t}.max`, maxf);
  def(`${t}.copysign`, copysign);
  def(`${t}.abs`, (a) => Math.abs(a));
  def(`${t}.neg`, (a) => -a);
  def(`${t}.ceil`, Math.ceil);
  def(`${t}.floor`, Math.floor);
  def(`${t}.trunc`, Math.trunc);
  def(`${t}.nearest`, rne);
  def(`${t}.sqrt`, (a) => r(Math.sqrt(a)));
  def(`${t}.eq`, (a, b) => +(a === b));
  def(`${t}.ne`, (a, b) => +(a !== b));
  def(`${t}.lt`, (a, b) => +(a < b));
  def(`${t}.gt`, (a, b) => +(a > b));
  def(`${t}.le`, (a, b) => +(a <= b));
  def(`${t}.ge`, (a, b) => +(a >= b));
}

// conversions
def("i32.wrap_i64", (a) => Number(BigInt.asIntN(32, a)));
def("i64.extend_i32_s", (a) => BigInt(a));
def("i64.extend_i32_u", (a) => BigInt(u32(a)));
const tr = (lo, hi, w) => (x) => {
  const t = truncToInt(x, lo, hi);
  return t === TRAP ? TRAP : w(t);
};
for (const t of ["f32", "f64"]) {
  def(`i32.trunc_${t}_s`, tr(-(2n ** 31n), 2n ** 31n - 1n, (v) => Number(v)));
  def(`i32.trunc_${t}_u`, tr(0n, 2n ** 32n - 1n, (v) => Number(v) | 0));
  def(`i64.trunc_${t}_s`, tr(MIN64, MAX64, (v) => v));
  def(`i64.trunc_${t}_u`, tr(0n, 2n ** 64n - 1n, (v) => i64(v)));
  def(`i32.trunc_sat_${t}_s`, (x) => Number(truncSat(x, -(2n ** 31n), 2n ** 31n - 1n)));
  def(`i32.trunc_sat_${t}_u`, (x) => Number(truncSat(x, 0n, 2n ** 32n - 1n)) | 0);
  def(`i64.trunc_sat_${t}_s`, (x) => truncSat(x, MIN64, MAX64));
  def(`i64.trunc_sat_${t}_u`, (x) => i64(truncSat(x, 0n, 2n ** 64n - 1n)));
}
def("f32.convert_i32_s", (a) => f32(a));
def("f32.convert_i32_u", (a) => f32(u32(a)));
def("f32.convert_i64_s", (a) => i64ToF32(a));
def("f32.convert_i64_u", (a) => i64ToF32(u64(a)));
def("f32.demote_f64", (a) => f32(a));
def("f64.convert_i32_s", (a) => a);
def("f64.convert_i32_u", (a) => u32(a));
def("f64.convert_i64_s", (a) => Number(a));
def("f64.convert_i64_u", (a) => Number(u64(a)));
def("f64.promote_f32", (a) => a);
def("i32.reinterpret_f32", (a) => (Number.isNaN(a) ? SKIP : f32bits(a)));
def("i64.reinterpret_f64", (a) => (Number.isNaN(a) ? SKIP : f64bits(a)));
def("f32.reinterpret_i32", (a) => bitsF32(a));
def("f64.reinterpret_i64", (a) => bitsF64(a));

// ---- values --------------------------------------------------------------------------------------------------------------------

const POOL = {
  i32: [0, 1, -1, 2, 7, 31, 32, 33, 0x7fffffff, MIN32, 0x12345678, -5, 255, 65535],
  i64: [0n, 1n, -1n, 2n, 63n, 64n, MAX64, MIN64, 0x123456789abcdefn, -5n, 4294967296n, 255n, 0x80000000n, 0xffffffffn],
  f32: [0, -0, 1, -1, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, f32(3.4028234663852886e38), f32(123.456), 16777216, f32(2147483648), f32(4294967296),
        f32(1e-30), f32(-0.1), Infinity, -Infinity, NaN],
  f64: [0, -0, 1, -1, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5, 1.7976931348623157e308, 123.456, 9007199254740992, 2147483647.5, 2147483648, -2147483648.9,
        4294967296, 18446744073709551616, 9223372036854775808, 5e-324, -0.1, Infinity, -Infinity, NaN],
};

function parseValue(t, s) {
  switch (t) {
    case "i32": return Number(s) | 0;
    case "i64": return BigInt.asIntN(64, BigInt(s));
    default:
      if (s === "nan") return NaN;
      if (s === "inf") return Infinity;
      if (s === "-inf") return -Infinity;
      if (s === "-0") return -0;
      return t === "f32" ? f32(Number(s)) : Number(s);
  }
}
function show(v) {
  if (v === TRAP) return "trap";
  if (typeof v === "bigint") return `${v}n`;
  if (Object.is(v, -0)) return "-0";
  return String(v);
}
function same(t, got, want) {
  if (t === "f32" || t === "f64") return (Number.isNaN(got) && Number.isNaN(want)) || Object.is(got, want);
  return got === want;
}
function cross(types) {
  let out = [[]];
  for (const t of types) out = out.flatMap((prefix) => POOL[t].map((v) => [...prefix, v]));
  return out;
}

// ---- host ----------------------------------------------------------------------------------------------------------------------

const HOSTS = {
  add3: (a, b, c) => (a + b + c) | 0,
  mul2: (a, b) => Math.imul(a, b),
  neg: (a) => -a,
};

const memory = manifest.memory ? new WebAssembly.Memory({ initial: manifest.memory.min, maximum: manifest.memory.max, shared: manifest.memory.shared }) : null;
const table = manifest.table ? new WebAssembly.Table({ element: "anyfunc", initial: manifest.table.initial }) : null;

const hex = (u8) => Array.from(u8, (x) => x.toString(16).padStart(2, "0")).join("");
const unhex = (s) => Uint8Array.from(s.match(/../g) ?? [], (h) => parseInt(h, 16));

// ---- modules -------------------------------------------------------------------------------------------------------------------

function validate(name, bytes, valid) {
  const engineValid = WebAssembly.validate(bytes);
  check(name, engineValid === valid, () => `WebAssembly.validate answered ${engineValid}, expected ${valid}`);
  if (!valid) {
    let threw = false;
    try {
      new WebAssembly.Module(bytes);
    } catch (e) {
      threw = e instanceof WebAssembly.CompileError;
    }
    check(name, threw, () => "new WebAssembly.Module accepted an invalid module");
  }
  if (wabt) {
    let ok = true, why = "";
    try {
      const features = { mutable_globals: true, sat_float_to_int: true, sign_extension: true, bulk_memory: true, simd: true, threads: true };
      const m = wabt.readWasm(bytes, features);
      m.validate(features);
      m.destroy();
    } catch (e) {
      ok = false;
      why = String(e.message ?? e).split("\n")[0];
    }
    check(name, ok === valid, () => `wabt validation ${ok ? "passed" : "failed: " + why}, expected ${valid ? "pass" : "fail"}`);
  }
}

const argSets = (m) => cross(m.params);

function runOpModule(m, inst) {
  const f = inst.exports.f;
  for (const args of argSets(m)) {
    const ref = REF[m.name];
    if (!ref) {
      fail(m.name, "no reference semantics");
      return;
    }
    const want = ref(...args);
    if (want === SKIP) continue;
    let got;
    try {
      got = f(...args);
    } catch (e) {
      got = e instanceof WebAssembly.RuntimeError ? TRAP : `threw ${e}`;
    }
    check(m.name, typeof got !== "string" && same(m.result, got, want), () => `f(${args.map(show).join(", ")}) = ${show(got)}, expected ${show(want)}`);
  }
}

// v128 instructions: operands in memory at 0, 16, 32; result at 48
const lanes = {
  f32: [
    [1, 2, 3, 4], [-1.5, 0.5, 2.5, -0], [NaN, Infinity, -Infinity, 0], [4, 9, 16, 25], [-2.5, 1.5, 0.5, -0.5], [1e30, -1e30, f32(0.1), 7],
  ],
};
const vecF32 = (a) => new Float32Array(a);
const asI32 = (v) => new Int32Array(v.buffer.slice(0));
const asF32 = (v) => new Float32Array(v.buffer.slice(0));
const vbits = (a) => Int32Array.from(a);
const lanewise = (fn) => (...vs) => vecF32(Array.from({ length: 4 }, (_, i) => fn(...vs.map((v) => v[i]))));
const lanemask = (fn) => (...vs) => vbits(Array.from({ length: 4 }, (_, i) => (fn(...vs.map((v) => v[i])) ? -1 : 0)));
const V = {
  "f32x4.abs": [lanewise(Math.abs), "f32"], "f32x4.neg": [lanewise((a) => -a), "f32"], "f32x4.sqrt": [lanewise((a) => f32(Math.sqrt(a))), "f32"],
  "f32x4.ceil": [lanewise(Math.ceil), "f32"], "f32x4.floor": [lanewise(Math.floor), "f32"], "f32x4.trunc": [lanewise(Math.trunc), "f32"],
  "f32x4.nearest": [lanewise(rne), "f32"],
  "f32x4.add": [lanewise((a, b) => f32(a + b)), "f32"], "f32x4.sub": [lanewise((a, b) => f32(a - b)), "f32"],
  "f32x4.mul": [lanewise((a, b) => f32(a * b)), "f32"], "f32x4.div": [lanewise((a, b) => f32(a / b)), "f32"],
  "f32x4.min": [lanewise(minf), "f32"], "f32x4.max": [lanewise(maxf), "f32"],
  "f32x4.pmin": [lanewise((a, b) => (b < a ? b : a)), "f32"], "f32x4.pmax": [lanewise((a, b) => (a < b ? b : a)), "f32"],
  "f32x4.eq": [lanemask((a, b) => a === b), "bits"], "f32x4.ne": [lanemask((a, b) => a !== b), "bits"], "f32x4.lt": [lanemask((a, b) => a < b), "bits"],
  "f32x4.gt": [lanemask((a, b) => a > b), "bits"], "f32x4.le": [lanemask((a, b) => a <= b), "bits"], "f32x4.ge": [lanemask((a, b) => a >= b), "bits"],
  "v128.not": [(a) => vbits(asI32(a).map((x) => ~x)), "bits"],
  "v128.and": [(a, b) => vbits(asI32(a).map((x, i) => x & asI32(b)[i])), "bits"],
  "v128.or": [(a, b) => vbits(asI32(a).map((x, i) => x | asI32(b)[i])), "bits"],
  "v128.xor": [(a, b) => vbits(asI32(a).map((x, i) => x ^ asI32(b)[i])), "bits"],
  "v128.andnot": [(a, b) => vbits(asI32(a).map((x, i) => x & ~asI32(b)[i])), "bits"],
  "v128.bitselect": [(a, b, c) => vbits(asI32(a).map((x, i) => (x & asI32(c)[i]) | (asI32(b)[i] & ~asI32(c)[i]))), "bits"],
  "i32x4.add": [(a, b) => vbits(asI32(a).map((x, i) => (x + asI32(b)[i]) | 0)), "bits"],
  "i32x4.sub": [(a, b) => vbits(asI32(a).map((x, i) => (x - asI32(b)[i]) | 0)), "bits"],
  "i32x4.mul": [(a, b) => vbits(asI32(a).map((x, i) => Math.imul(x, asI32(b)[i]))), "bits"],
};

function runVectorModule(m, inst) {
  const mem = new Uint8Array(memory.buffer);
  const f = inst.exports.f;
  const nvec = { unary: 1, binary: 2, ternary: 3, shuffle: 2, splat: 0, extract: 1, replace: 1, any_true: 1 }[m.shape];
  const operandSets = [];
  const poolVecs = lanes.f32.map(vecF32);
  const build = (n, acc) => (n === 0 ? [acc] : poolVecs.flatMap((v) => build(n - 1, [...acc, v])));
  for (const ops of build(nvec, [])) operandSets.push(ops);
  const scalars = m.shape === "splat" || m.shape === "replace" ? (m.scalar === "i32" ? POOL.i32 : POOL.f32) : [undefined];

  for (const ops of operandSets) {
    for (const s of scalars) {
      ops.forEach((v, i) => mem.set(new Uint8Array(v.buffer), i * 16));
      mem.fill(0xcc, 48, 64);
      const args = s === undefined ? [0] : [0, s];
      const label = `${m.name}(${ops.map((v) => `[${Array.from(v)}]`).join(" ")}${s === undefined ? "" : " " + s}) lane ${m.lane ?? "-"}`;
      const got = f(...args);
      const out = mem.slice(48, 64);
      let want, kind = "bits", scalarWant;
      switch (m.shape) {
        case "unary": case "binary": case "ternary": {
          const [fn, k] = V[m.ref];
          want = fn(...ops);
          kind = k;
          break;
        }
        case "shuffle": {
          const bytes = new Uint8Array(32);
          bytes.set(new Uint8Array(ops[0].buffer), 0);
          bytes.set(new Uint8Array(ops[1].buffer), 16);
          want = Uint8Array.from(m.shuffle, (l) => bytes[l]);
          break;
        }
        case "splat":
          want = m.ref === "i32x4.splat" ? new Int32Array(4).fill(s) : new Float32Array(4).fill(s);
          kind = m.ref === "i32x4.splat" ? "bits" : "f32";
          break;
        case "extract":
          scalarWant = m.ref === "i32x4.extract_lane" ? asI32(ops[0])[m.lane] : asF32(ops[0])[m.lane];
          break;
        case "replace": {
          const w = ops[0].slice();
          if (m.ref === "i32x4.replace_lane") {
            const wi = asI32(w);
            wi[m.lane] = s;
            want = wi;
          } else {
            w[m.lane] = s;
            want = w;
            kind = "f32";
          }
          break;
        }
        case "any_true":
          scalarWant = +asI32(ops[0]).some((x) => x !== 0);
          break;
      }
      if (scalarWant !== undefined) {
        const t = m.ref === "f32x4.extract_lane" ? "f32" : "i32";
        check(m.name, same(t, got, scalarWant), () => `${label} = ${show(got)}, expected ${show(scalarWant)}`);
      } else if (kind === "f32") {
        const g = new Float32Array(out.buffer.slice(0));
        check(m.name, Array.from(want).every((w, i) => same("f32", g[i], w)), () => `${label} = [${Array.from(g)}], expected [${Array.from(want)}]`);
      } else {
        const w = new Uint8Array(want.buffer.slice(want.byteOffset, want.byteOffset + 16));
        check(m.name, hex(out) === hex(w), () => `${label} = ${hex(out)}, expected ${hex(w)}`);
      }
    }
  }
}

function runCall(m, inst, call) {
  const where = `${m.name}.${call.export}(${call.args.map((a) => a.v).join(", ")})`;
  const mem = memory ? new Uint8Array(memory.buffer) : null;
  for (const w of call.memBefore ?? []) mem.set(unhex(w.hex), w.at);
  const args = call.args.map((a) => parseValue(a.t, a.v));
  let got;
  try {
    got = inst.exports[call.export](...args);
  } catch (e) {
    got = e instanceof WebAssembly.RuntimeError ? TRAP : `threw ${e}`;
  }
  if (call.trap) {
    check(where, got === TRAP, () => `expected a trap, got ${show(got)}`);
  } else if (call.expect) {
    const want = parseValue(call.expect.t, call.expect.v);
    check(where, typeof got !== "string" && same(call.expect.t, got, want), () => `got ${show(got)}, expected ${show(want)}`);
  } else {
    check(where, got === undefined, () => `got ${show(got)}, expected no result`);
  }
  for (const w of call.memAfter ?? []) {
    const want = unhex(w.hex);
    const have = mem.slice(w.at, w.at + want.length);
    check(where, hex(have) === hex(want), () => `memory at ${w.at} holds ${hex(have)}, expected ${hex(want)}`);
  }
}

for (const m of manifest.modules) {
  const bytes = new Uint8Array(fs.readFileSync(path.join(dir, m.file)));
  validate(m.name, bytes, m.valid !== false);
  if (m.valid === false) continue;

  const imports = { env: {}, h: {} };
  if (memory) imports.env.memory = memory;
  if (table) imports.env.table = table;
  for (const [field, host] of Object.entries(m.hosts ?? {})) imports.h[field] = HOSTS[host];

  let inst;
  try {
    inst = new WebAssembly.Instance(new WebAssembly.Module(bytes), imports);
  } catch (e) {
    fail(m.name, `instantiation failed: ${e}`);
    continue;
  }

  for (const slot of m.slots ?? []) table.set(slot.slot, inst.exports[slot.export]);

  if (m.op) runOpModule(m, inst);
  if (m.shape) runVectorModule(m, inst);
  for (const call of m.calls ?? []) runCall(m, inst, call);
}

console.log(`${manifest.modules.length} modules, ${checks} checks, ${failures.length} failures${wabt ? " (wasm validators: engine, wabt)" : " (wasm validator: engine)"}`);
for (const f of failures.slice(0, 60)) console.log("FAIL " + f);
if (failures.length > 60) console.log(`... and ${failures.length - 60} more`);
process.exit(failures.length ? 1 : 0);
