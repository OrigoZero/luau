// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#pragma once

#include "Luau/CodeGen.h"
#include "Luau/CodeGenOptions.h"
#include "Luau/LoweringStats.h"

#include <string>
#include <vector>

#include <stdint.h>

struct lua_State;
struct Proto;

namespace Luau
{
namespace CodeGen
{

struct IrBuilder;

// Collects the functions of the module rooted at 'root' that code generation lowers, indexed by bytecode id
// Entries that are not lowered are null
void gatherFunctions(std::vector<Proto*>& results, Proto* root, unsigned int flags, bool hasNativeFunctions = false);

// Runs the target-independent part of code generation on IR built from bytecode: unused block removal, CFG analysis, constant propagation,
// block linearization and dead store marking
// On success 'sortedBlocks' holds the lowering order of blocks and the last use of each value is computed
// No instruction set is involved, so the result is the same on every target
bool optimizeIr(
    IrBuilder& ir,
    const CompilationOptions& options,
    LoweringStats* stats,
    CodeGenCompilationResult& result,
    std::vector<uint32_t>& sortedBlocks
);

// Builds and optimizes IR for the Lua function at stack index 'idx' and for each function inside it that code generation lowers
// Returns the IR of all of them as text
std::string getIr(lua_State* L, int idx, const CompilationOptions& options = {});

} // namespace CodeGen
} // namespace Luau
