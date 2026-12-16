// This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
#include "lua.h"
#include "lualib.h"
#include "luacode.h"

#include "lstate.h"
#include "lgc.h"
#include "ltable.h"

#include "doctest.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace
{

struct SlicesFixture
{
    std::unique_ptr<lua_State, void (*)(lua_State*)> state;
    lua_State* L;

    SlicesFixture()
        : state(luaL_newstate(), lua_close)
        , L(state.get())
    {
        luaL_openlibs(L);
    }

    void run(const char* source)
    {
        size_t size = 0;
        char* bytecode = luau_compile(source, strlen(source), nullptr, &size);
        int loaded = luau_load(L, "=slices", bytecode, size, 0);
        free(bytecode);
        REQUIRE(loaded == 0);
        int status = lua_pcall(L, 0, 0, 0);
        INFO((status == 0 ? "" : lua_tostring(L, -1)));
        REQUIRE(status == 0);
    }

    LuaTable* global(const char* name)
    {
        lua_getglobal(L, name);
        REQUIRE(lua_istable(L, -1));
        LuaTable* t = hvalue(L->top - 1);
        lua_pop(L, 1);
        return t;
    }

    // run a full collection, then step the next cycle until the collector holds `t' part-way through its slots
    void stepInto(LuaTable* t)
    {
        lua_gc(L, LUA_GCCOLLECT, 0);

        for (int i = 0; i < 1000000 && L->global->gcpartial != t; ++i)
            lua_gc(L, LUA_GCSTEP, 1);

        REQUIRE(L->global->gcpartial == t);
        REQUIRE(L->global->gcpartialpos > 0);
    }

    // run `source' with the collector stopped, so only the change it makes to the table can end the slicing
    void runStopped(const char* source)
    {
        lua_gc(L, LUA_GCSTOP, 0);
        run(source);
        lua_gc(L, LUA_GCRESTART, 0);
    }

    // a full collection, then allocations that take the memory of every object it freed
    void collectAndReuse()
    {
        lua_gc(L, LUA_GCCOLLECT, 0);
        run("for i = 1, 16384 do local junk = { tag = 0 } end");
    }

    void finishCycle()
    {
        for (int i = 0; i < 1000000 && L->global->gcstate != GCSpause; ++i)
            lua_gc(L, LUA_GCSTEP, 64);

        REQUIRE(L->global->gcstate == GCSpause);
    }

    // every collectable value `t' holds is a live object the cycle that just ended kept
    void requireLiveEntries(LuaTable* t)
    {
        for (int i = 0; i < t->sizearray; ++i)
        {
            const TValue* v = &t->array[i];
            if (iscollectable(v))
                REQUIRE(gcvalue(v)->gch.tt == ttype(v));
        }

        if (t->node == &luaH_dummynode)
            return;

        for (int i = 0; i < sizenode(t); ++i)
        {
            LuaNode* n = gnode(t, i);
            if (ttisnil(gval(n)))
                continue;
            if (iscollectable(gval(n)))
                REQUIRE(gcvalue(gval(n))->gch.tt == ttype(gval(n)));
        }
    }
};

} // namespace


namespace
{

// the slices of `gcpartial' already traversed hold no white reference, and the position stays inside the table
const char* partialViolation(lua_State* L)
{
    global_State* g = L->global;
    LuaTable* h = g->gcpartial;
    if (!h)
        return nullptr;
    if (h->tt != LUA_TTABLE)
        return "gcpartial is not a table";
    if (!isblack(obj2gco(h)))
        return "gcpartial is not black";
    if (g->gcstate != GCSpropagate && g->gcstate != GCSpropagateagain)
        return "gcpartial is held outside propagation";

    int hsize = h->node == &luaH_dummynode ? 0 : sizenode(h);
    int slots = h->sizearray + hsize;
    if (g->gcpartialpos <= 0 || g->gcpartialpos > slots)
        return "gcpartialpos is outside the table";

    for (int s = g->gcpartialpos; s < slots; ++s)
    {
        if (s >= hsize)
        {
            const TValue* v = &h->array[s - hsize];
            if (iscollectable(v) && iswhite(gcvalue(v)))
                return "a traversed array slot holds a white object";
        }
        else
        {
            LuaNode* n = gnode(h, s);
            if (ttisnil(gval(n)))
                continue;
            if (iscollectable(gval(n)) && iswhite(gcvalue(gval(n))))
                return "a traversed node holds a white value";
            if (gkey(n)->tt >= LUA_TSTRING && gkey(n)->tt != LUA_TDEADKEY && iswhite(gkey(n)->value.gc))
                return "a traversed node holds a white key";
        }
    }
    return nullptr;
}

const char* gFuzzViolation = nullptr;
int gFuzzChecks = 0;
int gFuzzSliced = 0;

void fuzzInterrupt(lua_State* L, int gc)
{
    if (gc >= 0 || gFuzzViolation)
        return;
    ++gFuzzChecks;
    if (L->global->gcpartial)
        ++gFuzzSliced;
    if (const char* v = partialViolation(L))
        gFuzzViolation = v;
    lua_gc(L, LUA_GCSTEP, 1);
    if (const char* v = partialViolation(L))
        gFuzzViolation = v;
}

} // namespace

TEST_SUITE_BEGIN("GcTableSlices");

TEST_CASE_FIXTURE(SlicesFixture, "a_large_table_is_traversed_in_slices")
{
    run("big = table.create(4096) for i = 1, 4096 do big[i] = { tag = i } end");
    LuaTable* big = global("big");

    stepInto(big);
    CHECK(L->global->gcpartialpos < big->sizearray);
    CHECK(isblack(obj2gco(big)));

    int before = L->global->gcpartialpos;
    lua_gc(L, LUA_GCSTEP, 1);
    CHECK((L->global->gcpartial != big || L->global->gcpartialpos < before));

    finishCycle();
    requireLiveEntries(big);
    run("for i = 1, 4096 do assert(big[i].tag == i) end");
}

TEST_CASE_FIXTURE(SlicesFixture, "a_small_table_is_traversed_whole")
{
    run("small = table.create(256) for i = 1, 256 do small[i] = { tag = i } end");
    LuaTable* small = global("small");

    lua_gc(L, LUA_GCCOLLECT, 0);
    for (int i = 0; i < 100000 && L->global->gcstate != GCSpause; ++i)
    {
        lua_gc(L, LUA_GCSTEP, 1);
        CHECK(L->global->gcpartial != small);
    }

    requireLiveEntries(small);
}

TEST_CASE_FIXTURE(SlicesFixture, "a_sort_moving_untraversed_entries_into_traversed_slots_keeps_them")
{
    // the slots are traversed from the last one down, so reversing the array moves entries not yet marked into slots already marked
    run("big = table.create(4096) for i = 1, 4096 do big[i] = { tag = i } end");
    LuaTable* big = global("big");

    stepInto(big);
    runStopped("table.sort(big, function(a, b) return a.tag > b.tag end)");
    CHECK(L->global->gcpartial != big);

    finishCycle();
    requireLiveEntries(big);
    collectAndReuse();
    run("for i = 1, 4096 do assert(big[i].tag == 4097 - i) end");
}

TEST_CASE_FIXTURE(SlicesFixture, "a_resize_while_traversed_in_slices_keeps_every_entry")
{
    // growing the hash part moves every array slot up the traversal order, past the slots already traversed; every key and value
    // in the hash part is a number, which no barrier sees
    run("big = {} for i = 1, 4096 do big[i] = { tag = i } end for i = 1, 600 do big[i + 0.25] = i end");
    LuaTable* big = global("big");

    stepInto(big);
    int hashBefore = sizenode(big);
    runStopped("for i = 1, 3000 do big[i + 0.5] = i end");
    REQUIRE(sizenode(big) > hashBefore);
    CHECK(L->global->gcpartial != big);

    finishCycle();
    requireLiveEntries(big);
    collectAndReuse();
    run("for i = 1, 4096 do assert(big[i].tag == i) end");
}

TEST_CASE_FIXTURE(SlicesFixture, "a_hash_collision_while_traversed_in_slices_keeps_every_entry")
{
    // a new key whose main position holds a node out of its own main position moves that node into a free slot, which is taken
    // from the top of the hash part, where the traversal starts; the keys and values added are numbers, which no barrier sees
    run("dict = {} for i = 1, 2100 do dict['key' .. i] = { tag = i } end");
    LuaTable* dict = global("dict");

    stepInto(dict);
    int sizeBefore = sizenode(dict);
    runStopped("for i = 1, 500 do dict[i + 0.5] = i end");
    REQUIRE(sizenode(dict) == sizeBefore);
    CHECK(L->global->gcpartial != dict);

    finishCycle();
    requireLiveEntries(dict);
    collectAndReuse();
    run("for i = 1, 2100 do assert(dict['key' .. i].tag == i) end");
}

TEST_CASE_FIXTURE(SlicesFixture, "a_store_into_traversed_slots_keeps_the_stored_value")
{
    run("big = table.create(4096) for i = 1, 4096 do big[i] = { tag = i } end");
    LuaTable* big = global("big");

    stepInto(big);
    runStopped("big[4096] = { tag = 'stored' }");
    CHECK(L->global->gcpartial != big);

    finishCycle();
    requireLiveEntries(big);
    collectAndReuse();
    run("assert(big[4096].tag == 'stored')");
}


TEST_CASE_FIXTURE(SlicesFixture, "random_table_work_keeps_the_sliced_table_invariant")
{
    gFuzzViolation = nullptr;
    gFuzzChecks = 0;
    gFuzzSliced = 0;
    lua_gc(L, LUA_GCSETGOAL, 101);
    lua_gc(L, LUA_GCSETSTEPSIZE, 1);
    lua_callbacks(L)->interrupt = fuzzInterrupt;

    const int seeds = 3;
    lua_pushinteger(L, 200);
    lua_setglobal(L, "ITER");

    for (int seed = 1; seed <= seeds && !gFuzzViolation; ++seed)
    {
        INFO(seed);
        lua_pushinteger(L, seed);
        lua_setglobal(L, "SEED");
        run(R"(
        math.randomseed(SEED)
        local pool = {}
        local function obj(i) return { tag = i } end
        local function big(kind)
            local n = math.random(520, 3000)
            local t
            if kind == 1 then
                t = table.create(n)
                for i = 1, n do t[i] = obj(i) end
            elseif kind == 2 then
                t = {}
                for i = 1, n do t["k" .. i] = obj(i) end
            else
                t = {}
                for i = 1, n do t[i] = obj(i) end
                for i = 1, math.random(1, 600) do t[i + 0.5] = obj(i) end
            end
            return t
        end
        for i = 1, 6 do pool[i] = big(math.random(1, 3)) end
        for step = 1, ITER do
            local i = math.random(1, #pool)
            local t = pool[i]
            local op = math.random(1, 22)
            if table.isfrozen(t) then
                if op < 4 then pool[i] = table.clone(t) end
            elseif op == 1 then pool[i] = big(math.random(1, 3))
            elseif op == 2 then t[math.random(1, 4000)] = obj(step)
            elseif op == 3 then t[math.random(1, 4000)] = nil
            elseif op == 4 then t["k" .. math.random(1, 4000)] = obj(step)
            elseif op == 5 then t["k" .. math.random(1, 4000)] = nil
            elseif op == 6 then if #t > 0 then table.insert(t, math.random(1, #t), obj(step)) else table.insert(t, obj(step)) end
            elseif op == 7 then if #t > 1 then table.remove(t, math.random(1, #t)) end
            elseif op == 8 then local n = #t if n > 4 then table.move(t, math.random(1, n // 2), n, math.random(1, n)) end
            elseif op == 9 then local o = pool[math.random(1, #pool)] local n = #o if n > 4 and not table.isfrozen(o) then table.move(o, 1, n, math.random(1, 2000), t) end
            elseif op == 10 then local n = #t if n > 1 then pcall(table.sort, t, function(a, b) local junk = { a, b } return (type(a) == "table" and a.tag or 0) < (type(b) == "table" and b.tag or 0) end) end
            elseif op == 11 then table.clear(t)
            elseif op == 12 then pool[i] = table.clone(t)
            elseif op == 13 then table.freeze(t)
            elseif op == 14 then for k = 1, math.random(1, 300) do t[k + 0.25] = obj(k) end
            elseif op == 15 then for k = 1, math.random(1, 300) do t[k + 0.25] = nil end
            elseif op == 16 then local n = #t for k = n, math.max(1, n - math.random(1, 2000)), -1 do t[k] = nil end
            elseif op == 17 then for k = 1, math.random(1, 2000) do t[#t + 1] = obj(k) end
            elseif op == 18 then local c = coroutine.wrap(function() for k = 1, 50 do t[math.random(1, 3000)] = obj(k) coroutine.yield() end end) for k = 1, 50 do c() end
            elseif op == 19 then pool[i] = table.create(math.random(520, 4000), obj(step))
            elseif op == 20 then for k, v in t do if math.random(1, 3) == 1 then t[k] = nil end end
            elseif op == 21 then local u = table.pack(table.unpack(t, 1, math.min(#t, 3000))) pool[i] = u
            else for k = 1, 50 do local junk = {} end
            end
            for j = 1, #pool do
                for k, v in pool[j] do
                    if type(v) == "table" and v.tag == nil then error("entry lost its contents") end
                end
            end
        end
    )");
    }

    lua_callbacks(L)->interrupt = nullptr;
    INFO(gFuzzChecks);
    CHECK(gFuzzSliced > 0);
    CHECK(gFuzzViolation == nullptr);
    if (gFuzzViolation)
        MESSAGE(gFuzzViolation);
}

namespace
{

void stepAtSafepoints(lua_State* L, int gc)
{
    if (gc < 0)
        lua_gc(L, LUA_GCSTEP, 1);
}

} // namespace

// the whole heap verified (luaC_validate) at every collector step, while scripts mix large tables traversed in slices with the rest of
// what a program holds: closures over open and closed locals, suspended coroutines, weak tables, metatables, strings and buffers; some
// runs step the collector at bytecode safepoints, others run with it stopped and pay their allocation in large steps after
TEST_CASE_FIXTURE(SlicesFixture, "random_heap_work_keeps_the_heap_verified_at_every_step")
{
    lua_gc(L, LUA_GCSETGOAL, 101);
    lua_gc(L, LUA_GCSETSTEPSIZE, 1);
    lua_setheapverify(L, 1);

    run(R"(
    POOL = {}
    HELD = {}
    function obj(i) return { tag = i } end
    function big(kind)
        local n = math.random(520, 2500)
        local t
        if kind == 1 then
            t = table.create(n)
            for i = 1, n do t[i] = obj(i) end
        elseif kind == 2 then
            t = {}
            for i = 1, n do t["k" .. i] = obj(i) end
        else
            t = {}
            for i = 1, n do t[i] = obj(i) end
            for i = 1, math.random(1, 600) do t[i + 0.5] = obj(i) end
        end
        return t
    end
    function work(iterations)
        for step = 1, iterations do
            local i = math.random(1, #POOL)
            local t = POOL[i]
            local op = math.random(1, 24)
            if table.isfrozen(t) then
                if op < 6 then POOL[i] = table.clone(t) end
            elseif op == 1 then POOL[i] = big(math.random(1, 3))
            elseif op == 2 then t[math.random(1, 3000)] = obj(step)
            elseif op == 3 then t["k" .. math.random(1, 3000)] = nil
            elseif op == 4 then if #t > 0 then table.insert(t, math.random(1, #t), obj(step)) end
            elseif op == 5 then if #t > 1 then table.remove(t, math.random(1, #t)) end
            elseif op == 6 then local n = #t if n > 4 then table.move(t, math.random(1, n // 2), n, math.random(1, n)) end
            elseif op == 7 then local n = #t if n > 1 then pcall(table.sort, t, function(a, b) local junk = { a, b } return (type(a) == "table" and a.tag or 0) < (type(b) == "table" and b.tag or 0) end) end
            elseif op == 8 then table.clear(t)
            elseif op == 9 then POOL[i] = table.clone(t)
            elseif op == 10 then table.freeze(t)
            elseif op == 11 then local n = #t for k = n, math.max(1, n - math.random(1, 2000)), -1 do t[k] = nil end
            elseif op == 12 then for k = 1, math.random(1, 2000) do t[#t + 1] = obj(k) end
            elseif op == 13 then
                -- a suspended coroutine whose stack holds part of the table, and a closure over a local it keeps open
                local held = obj(step)
                local co = coroutine.create(function()
                    local mine = { t[1], t[2], held }
                    for k = 1, 3 do
                        mine[#mine + 1] = obj(k)
                        coroutine.yield(function() return mine, held end)
                    end
                end)
                coroutine.resume(co)
                HELD[math.random(1, 16)] = co
            elseif op == 14 then
                local co = HELD[math.random(1, 16)]
                if co and coroutine.status(co) == "suspended" then
                    local ok, f = coroutine.resume(co)
                    if ok and f then t[math.random(1, 3000)] = f end
                end
            elseif op == 15 then
                local weak = setmetatable({}, { __mode = if math.random(1, 2) == 1 then "k" else "v" })
                for k = 1, 600 do weak[obj(k)] = obj(k) end
                weak[t] = t
                HELD[math.random(17, 24)] = weak
            elseif op == 16 then
                setmetatable(t, { __index = POOL[math.random(1, #POOL)], __len = function() return 0 end })
            elseif op == 17 then
                local parts = {}
                for k = 1, 200 do parts[k] = tostring(k) .. "-" .. tostring(step) end
                t["s" .. step] = table.concat(parts, ",")
            elseif op == 18 then
                local b = buffer.create(math.random(4, 64))
                buffer.writeu32(b, 0, step)
                t[math.random(1, 3000)] = b
            elseif op == 19 then POOL[i] = table.create(math.random(520, 3000), obj(step))
            elseif op == 20 then for k, v in t do if math.random(1, 3) == 1 then t[k] = nil end end
            elseif op == 21 then
                local counter = 0
                local function bump() counter += 1 return counter end
                for k = 1, 100 do t["f" .. k] = bump end
            elseif op == 22 then rawset(t, obj(step), obj(step))
            else for k = 1, 50 do local junk = { obj(k) } end
            end
        end
        for j = 1, #POOL do
            for k, v in POOL[j] do
                if type(v) == "table" and getmetatable(v) == nil and v.tag == nil and next(v) ~= nil and not table.isfrozen(v) then
                    error("entry lost its contents")
                end
            end
        end
    end
    )");

    const int seeds = 2;
    for (int seed = 1; seed <= seeds; ++seed)
    {
        INFO(seed);
        lua_pushinteger(L, seed);
        lua_setglobal(L, "SEED");
        run("math.randomseed(SEED) POOL = {} for i = 1, 6 do POOL[i] = big(math.random(1, 3)) end");

        // the collector stepped at bytecode safepoints while the work runs
        lua_callbacks(L)->interrupt = stepAtSafepoints;
        run("work(120)");
        lua_callbacks(L)->interrupt = nullptr;

        // the collector stopped while the work runs, and paid in large steps after it, as a host pacing it across frames does
        for (int frame = 0; frame < 20; ++frame)
        {
            runStopped("work(6)");
            for (int i = 0; i < 4; ++i)
                lua_gc(L, LUA_GCSTEP, 64);
        }

        lua_gc(L, LUA_GCCOLLECT, 0);
    }

    lua_setheapverify(L, 0);
    CHECK(lua_getheapverify(L) == 0);
}

namespace
{

struct UnsoundTableReport
{
    std::string text;
};

int throwUnsoundTableReport(const char* expression, const char*, int, const char*)
{
    throw UnsoundTableReport{expression};
}

// the state the collector met in every sighting: a small record table (two keys, no array part) whose `sizearray' reads 4194304
// while its array pointer is null, which marking read at array[4194303] (fault address 0x3fffffc)
LuaTable* makeUnsoundRecord(lua_State* L)
{
    lua_createtable(L, 0, 2);
    lua_pushnumber(L, 1);
    lua_setfield(L, -2, "a");
    lua_pushnumber(L, 2);
    lua_setfield(L, -2, "b");
    lua_setglobal(L, "record");
    lua_getglobal(L, "record");
    LuaTable* t = hvalue(L->top - 1);
    lua_pop(L, 1);
    REQUIRE(t->array == NULL);
    REQUIRE(t->lsizenode == 1);
    return t;
}

} // namespace

TEST_CASE_FIXTURE(SlicesFixture, "issue_27043_an_incremental_step_reports_a_table_whose_sizes_do_not_match_its_storage")
{
    LuaTable* t = makeUnsoundRecord(L);
    lua_gc(L, LUA_GCCOLLECT, 0);

    Luau::AssertHandler previous = Luau::assertHandler();
    Luau::assertHandler() = throwUnsoundTableReport;
    t->sizearray = 4194304;

    std::string report;
    try
    {
        for (int i = 0; i < 1000000; ++i)
            lua_gc(L, LUA_GCSTEP, 1);
    }
    catch (const UnsoundTableReport& e)
    {
        report = e.text;
    }

    t->sizearray = 0;
    Luau::assertHandler() = previous;
    lua_gc(L, LUA_GCCOLLECT, 0);

    INFO(report);
    CHECK(report.find("sizes do not match its storage") != std::string::npos);
    CHECK(report.find("sizearray 4194304") != std::string::npos);
    CHECK(report.find("lsizenode 1") != std::string::npos);
    char address[32];
    snprintf(address, sizeof(address), "table %p", (void*)t);
    CHECK(report.find(address) != std::string::npos);
    run("assert(record.a == 1 and record.b == 2)");
}

TEST_CASE_FIXTURE(SlicesFixture, "issue_34483_a_full_collection_reports_a_table_whose_sizes_do_not_match_its_storage")
{
    LuaTable* t = makeUnsoundRecord(L);

    Luau::AssertHandler previous = Luau::assertHandler();
    Luau::assertHandler() = throwUnsoundTableReport;
    t->sizearray = 4194304;

    std::string report;
    try
    {
        lua_gc(L, LUA_GCCOLLECT, 0);
    }
    catch (const UnsoundTableReport& e)
    {
        report = e.text;
    }

    t->sizearray = 0;
    Luau::assertHandler() = previous;
    lua_gc(L, LUA_GCCOLLECT, 0);

    INFO(report);
    CHECK(report.find("sizes do not match its storage") != std::string::npos);
    CHECK(report.find("sizearray 4194304") != std::string::npos);
    char array[32];
    snprintf(array, sizeof(array), "array %p,", (void*)nullptr);
    CHECK(report.find(array) != std::string::npos);
    run("assert(record.a == 1 and record.b == 2)");
}

TEST_CASE_FIXTURE(SlicesFixture, "heap_verification_reports_a_table_whose_sizes_do_not_match_its_storage")
{
    LuaTable* t = makeUnsoundRecord(L);

    Luau::AssertHandler previous = Luau::assertHandler();
    Luau::assertHandler() = throwUnsoundTableReport;
    t->sizearray = 4194304;

    std::string report;
    try
    {
        lua_verifyheap(L);
    }
    catch (const UnsoundTableReport& e)
    {
        report = e.text;
    }

    t->sizearray = 0;
    Luau::assertHandler() = previous;

    INFO(report);
    CHECK(report.find("heap verification failed") != std::string::npos);
    CHECK(report.find("sizearray 4194304") != std::string::npos);
    char address[32];
    snprintf(address, sizeof(address), "table %p", (void*)t);
    CHECK(report.find(address) != std::string::npos);
    lua_verifyheap(L);
}

TEST_CASE_FIXTURE(SlicesFixture, "heap_verification_reports_a_traversed_slot_holding_an_object_the_mark_has_not_reached")
{
    run("big = table.create(2000, true)");
    LuaTable* t = global("big");
    stepInto(t);
    lua_gc(L, LUA_GCSTOP, 0);

    // a white table stored into the last slot, which the traversal has already marked, without the barrier a store meets
    lua_createtable(L, 0, 0);
    LuaTable* white = hvalue(L->top - 1);
    REQUIRE(iswhite(obj2gco(white)));
    TValue saved = t->array[t->sizearray - 1];
    sethvalue(L, &t->array[t->sizearray - 1], white);

    Luau::AssertHandler previous = Luau::assertHandler();
    Luau::assertHandler() = throwUnsoundTableReport;

    std::string report;
    try
    {
        lua_verifyheap(L);
    }
    catch (const UnsoundTableReport& e)
    {
        report = e.text;
    }

    t->array[t->sizearray - 1] = saved;
    Luau::assertHandler() = previous;
    lua_pop(L, 1);
    lua_gc(L, LUA_GCRESTART, 0);

    INFO(report);
    CHECK(report.find("heap verification failed: !(isblack(f) && iswhite(t))") != std::string::npos);
    CHECK(report.find("traversed in slices") != std::string::npos);
    char referent[48];
    snprintf(referent, sizeof(referent), "it refers to table %p", (void*)white);
    CHECK(report.find(referent) != std::string::npos);
    lua_verifyheap(L);
}

TEST_SUITE_END();
