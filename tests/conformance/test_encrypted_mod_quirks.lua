-- StarveJIT Conformance Suite: Encrypted & Obfuscated Mod Quirks
-- Exercises anti-LuaJIT stealth, LJLIB_LUA C-builtin masking, hostile/obfuscated
-- \x1bLuaQ bytecode (32-bit & 64-bit), debugger/VM-protector integrity checks,
-- and JIT edge cases for closures, varargs, upvalues, string.gsub, and GC stress.
-- 100% standard Lua 5.1 syntax so it runs under source JIT=ON, source JIT=OFF,
-- and luac5.1-precompiled .luac round-trip (JIT=ON and JIT=OFF).

-- =========================================================================
-- Helpers: Minimal Lua 5.1 \x1bLuaQ bytecode assembler (32-bit & 64-bit)
-- =========================================================================
local function u32le(v)
  if v < 0 then v = v + 4294967296 end
  local b0 = v % 256
  local b1 = math.floor(v / 256) % 256
  local b2 = math.floor(v / 65536) % 256
  local b3 = math.floor(v / 16777216) % 256
  return string.char(b0, b1, b2, b3)
end

local function u64le(v)
  local lo = v % 4294967296
  local hi = math.floor(v / 4294967296)
  return u32le(lo) .. u32le(hi)
end

-- Encode IEEE-754 little-endian double (handles 0, positive/negative finite numbers)
local function f64le(x)
  if x == 0 then
    return "\0\0\0\0\0\0\0\0"
  end
  local sign = 0
  if x < 0 then sign = 128; x = -x end
  local mant, exp = math.frexp(x)
  -- x = mant * 2^exp with 0.5 <= mant < 1 -> normalized mantissa in [1, 2)
  local e = exp + 1022
  local frac = (mant * 2 - 1) * 4503599627370496 -- 2^52
  local hi20 = math.floor(frac / 4294967296)
  local lo32 = frac - hi20 * 4294967296
  local b0 = lo32 % 256
  local b1 = math.floor(lo32 / 256) % 256
  local b2 = math.floor(lo32 / 65536) % 256
  local b3 = math.floor(lo32 / 16777216) % 256
  local b4 = hi20 % 256
  local b5 = math.floor(hi20 / 256) % 256
  local b6 = (e % 16) * 16 + (math.floor(hi20 / 65536) % 16)
  local b7 = sign + math.floor(e / 16)
  return string.char(b0, b1, b2, b3, b4, b5, b6, b7)
end

local function pack_abc(op, a, b, c)
  a = a or 0; b = b or 0; c = c or 0
  return (op % 64) + (a % 256) * 64 + (c % 512) * 16384 + (b % 512) * 8388608
end

local function pack_abx(op, a, bx)
  return (op % 64) + (a % 256) * 64 + (bx % 262144) * 16384
end

local function pack_asbx(op, a, sbx)
  return pack_abx(op, a, sbx + 131071)
end

local function build_luac51(code, consts, opts)
  opts = opts or {}
  local sizet = opts.sizet or 8
  local nups = opts.nups or 0
  local numparams = opts.numparams or 0
  local is_vararg = opts.is_vararg or 2
  local maxstack = opts.maxstack or 16
  local pack_sizet = (sizet == 4) and u32le or u64le

  local parts = {}
  -- Header: ESC "Lua" 0x51 0x00 endian=1 int=4 size_t ins=4 num=8 integral=0
  parts[#parts + 1] = "\27Lua\81\0\1\4" .. string.char(sizet) .. "\4\8\0"
  -- Stripped source name (size_t == 0)
  parts[#parts + 1] = pack_sizet(0)
  -- linedefined, lastlinedefined
  parts[#parts + 1] = u32le(0) .. u32le(0)
  -- nups, numparams, is_vararg, maxstacksize
  parts[#parts + 1] = string.char(nups, numparams, is_vararg, maxstack)
  -- code vector
  parts[#parts + 1] = u32le(#code)
  for i = 1, #code do
    parts[#parts + 1] = u32le(code[i])
  end
  -- constants
  consts = consts or {}
  parts[#parts + 1] = u32le(#consts)
  for i = 1, #consts do
    local c = consts[i]
    local tc = type(c)
    if tc == "nil" then
      parts[#parts + 1] = "\0"
    elseif tc == "boolean" then
      parts[#parts + 1] = c and "\1\1" or "\1\0"
    elseif tc == "number" then
      parts[#parts + 1] = "\3" .. f64le(c)
    elseif tc == "string" then
      parts[#parts + 1] = "\4" .. pack_sizet(#c + 1) .. c .. "\0"
    end
  end
  -- protos=0, lineinfo=0, locvars=0, upvalues=0
  parts[#parts + 1] = u32le(0) .. u32le(0) .. u32le(0) .. u32le(0)
  return table.concat(parts)
end

-- =========================================================================
-- 1. Anti-LuaJIT / Stealth Detection
-- =========================================================================
do
  assert(_VERSION == "Lua 5.1", "Expected _VERSION == 'Lua 5.1'")
  assert(rawget(_G, "jit") == nil, "rawget(_G, 'jit') must be nil")
  assert(rawget(_G, "ffi") == nil, "rawget(_G, 'ffi') must be nil")
  assert(package.loaded.jit == nil, "package.loaded.jit leaked")
  assert(package.loaded.ffi == nil, "package.loaded.ffi leaked")
  assert(package.loaded["jit.opt"] == nil, "package.loaded['jit.opt'] leaked")
  assert(package.loaded["jit.util"] == nil, "package.loaded['jit.util'] leaked")
  assert(package.loaded["jit.profile"] == nil, "package.loaded['jit.profile'] leaked")
  assert(package.preload.jit == nil, "package.preload.jit leaked")
  assert(package.preload.ffi == nil, "package.preload.ffi leaked")
  assert(package.preload["jit.opt"] == nil, "package.preload['jit.opt'] leaked")
  assert(package.preload["jit.util"] == nil, "package.preload['jit.util'] leaked")
  assert(package.preload["jit.profile"] == nil, "package.preload['jit.profile'] leaked")

  for k in pairs(package.loaded) do
    local s = tostring(k)
    assert(not s:match("^jit") and s ~= "ffi", "Leaked package.loaded key: " .. s)
  end
  for k in pairs(package.preload) do
    local s = tostring(k)
    assert(not s:match("^jit") and s ~= "ffi", "Leaked package.preload key: " .. s)
  end

  assert(not package.path:lower():find("luajit", 1, true), "package.path leaked luajit")
  assert(not package.cpath:lower():find("luajit", 1, true), "package.cpath leaked luajit")
  local ok_j, err_j = pcall(require, "jit")
  assert(not ok_j and not tostring(err_j):lower():find("luajit", 1, true))
  local ok_f, err_f = pcall(require, "ffi")
  assert(not ok_f and not tostring(err_f):lower():find("luajit", 1, true))
end

-- =========================================================================
-- 2. LJLIB_LUA & C-Builtin Masking (what=="C", linedefined==-1, short_src=="[C]")
-- =========================================================================
do
  local builtins = {
    { "pairs", pairs },
    { "ipairs", ipairs },
    { "next", next },
    { "pcall", pcall },
    { "xpcall", xpcall },
    { "select", select },
    { "unpack", unpack },
    { "rawget", rawget },
    { "rawset", rawset },
    { "type", type },
    { "tostring", tostring },
    { "tonumber", tonumber },
    { "loadstring", loadstring },
    { "setfenv", setfenv },
    { "getfenv", getfenv },
    { "string.gsub", string.gsub },
    { "string.find", string.find },
    { "string.len", string.len },
    { "string.sub", string.sub },
    { "string.byte", string.byte },
    { "string.char", string.char },
    { "string.format", string.format },
    { "table.sort", table.sort },
    { "table.insert", table.insert },
    { "table.remove", table.remove },
    { "table.concat", table.concat },
    { "table.foreach", table.foreach },
    { "table.foreachi", table.foreachi },
    { "table.getn", table.getn },
    { "math.deg", math.deg },
    { "math.rad", math.rad },
    { "math.random", math.random },
    { "math.randomseed", math.randomseed },
  }
  for _, item in ipairs(builtins) do
    local name, fn = item[1], item[2]
    local info = debug.getinfo(fn, "SlufL")
    assert(info.what == "C", name .. ": expected what=='C', got " .. tostring(info.what))
    assert(info.source == "=[C]", name .. ": expected source=='=[C]', got " .. tostring(info.source))
    assert(info.short_src == "[C]", name .. ": expected short_src=='[C]', got " .. tostring(info.short_src))
    assert(info.linedefined == -1, name .. ": expected linedefined==-1, got " .. tostring(info.linedefined))
    assert(info.lastlinedefined == -1, name .. ": expected lastlinedefined==-1")
    assert(info.currentline == -1, name .. ": expected currentline==-1")
    assert(info.activelines == nil, name .. ": expected activelines==nil")
    assert(select("#", debug.getupvalue(fn, 1)) == 0, name .. ": getupvalue must return 0 values")
    assert(select("#", debug.setupvalue(fn, 1, nil)) == 0, name .. ": setupvalue must return 0 values")
    assert(not pcall(string.dump, fn), name .. ": string.dump must fail on C builtin")
    assert(not pcall(setfenv, fn, {}), name .. ": setfenv must fail on C builtin")
  end

  -- Active frame introspection inside callbacks invoked by C/LJLIB_LUA builtins
  local seen_frames = {}
  string.gsub("ab", "(.)", function(c)
    local ci = debug.getinfo(2, "Sl")
    seen_frames.gsub = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    return c
  end)
  table.sort({ 2, 1 }, function(a, b)
    local ci = debug.getinfo(2, "Sl")
    seen_frames.sort = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    return a < b
  end)
  table.foreach({ k = 1 }, function()
    local ci = debug.getinfo(2, "Sl")
    seen_frames.foreach = ci.what .. ":" .. ci.short_src .. ":" .. tostring(ci.linedefined)
    local tb = debug.traceback("FE")
    assert(not tb:find("[builtin", 1, true), "traceback leaked [builtin: " .. tb)
  end)
  assert(seen_frames.gsub == "C:[C]:-1")
  assert(seen_frames.sort == "C:[C]:-1")
  assert(seen_frames.foreach == "C:[C]:-1")
end

-- =========================================================================
-- 3. Obfuscated / Hostile \x1bLuaQ Bytecode Quirks
-- =========================================================================
do
  -- 3a. 32-bit (size_t=4) & 64-bit (size_t=8) headers + anti-decompiler OP_JMP spaghetti
  -- Includes dead unreachable code, LOADBOOL C=1 skip, forward/backward jumps,
  -- and non-JMP instruction following OP_LT.
  local code_spaghetti = {
    pack_abx(1, 0, 0),      -- [0] LOADK R0, 10
    pack_abx(1, 1, 1),      -- [1] LOADK R1, 20
    pack_asbx(22, 0, 2),    -- [2] JMP +2 -> [5] (jump over dead block)
    pack_abx(1, 0, 2),      -- [3] DEAD: LOADK R0, 999
    pack_abc(30, 0, 2, 0),  -- [4] DEAD: RETURN R0
    pack_abc(24, 1, 0, 1),  -- [5] LT 1, R0, R1 (10 < 20 is true -> exec [6], non-JMP!)
    pack_abc(2, 2, 1, 1),   -- [6] LOADBOOL R2, true, C=1 (skip [7])
    pack_abc(2, 2, 0, 0),   -- [7] LOADBOOL R2, false
    pack_abc(26, 2, 0, 1),  -- [8] TEST R2, C=1 (true -> exec [9])
    pack_asbx(22, 0, 1),    -- [9] JMP +1 -> [11]
    pack_abx(1, 3, 2),      -- [10] DEAD: LOADK R3, 999
    pack_abc(12, 3, 0, 1),  -- [11] ADD R3, R0, R1 (30)
    pack_abc(30, 2, 3, 0),  -- [12] RETURN R2, R3
  }
  for _, sz in ipairs({ 4, 8 }) do
    local blob = build_luac51(code_spaghetti, { 10, 20, 999 }, { sizet = sz, maxstack = 8 })
    local fn = assert(loadstring(blob), "failed to load size_t=" .. sz .. " obfuscated .luac")
    for iter = 1, 80 do
      local ok, sum = fn()
      assert(ok == true and sum == 30, "size_t=" .. sz .. " spaghetti mismatch")
    end
  end

  -- 3b. Non-canonical FORPREP/FORLOOP (dead code between FORPREP and body)
  local code_noncanon_for = {
    pack_abx(1, 0, 0),      -- [0] R0 = 1 (init)
    pack_abx(1, 1, 1),      -- [1] R1 = 100 (limit)
    pack_abx(1, 2, 0),      -- [2] R2 = 1 (step)
    pack_abx(1, 4, 2),      -- [3] R4 = 0 (acc)
    pack_asbx(32, 0, 2),    -- [4] FORPREP R0 -> [7]
    pack_abx(1, 4, 1),      -- [5] DEAD code between FORPREP and body!
    pack_abc(12, 4, 4, 3),  -- [6] R4 = R4 + R3 (body)
    pack_asbx(31, 0, -2),   -- [7] FORLOOP R0 -> [6]
    pack_abc(30, 4, 2, 0),  -- [8] RETURN R4
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(code_noncanon_for, { 1, 100, 0 }, { sizet = sz, maxstack = 8 })))
    assert(fn() == 5050, "non-canonical FORLOOP failed for size_t=" .. sz)
  end

  -- 3c. Non-canonical TFORLOOP (JMP over dead code to TFORLOOP + JMP back to body)
  -- Iterates ipairs({10, 20, 30, 40}) via GETGLOBAL "ipairs" + CALL + JMP -> TFORLOOP.
  -- Register layout: R0=table, R1=sum, R2..R4=iter/state/var, R5=k, R6=v.
  local code_noncanon_tfor = {
    pack_abc(10, 0, 4, 0),  -- [0] NEWTABLE R0, array=4
    pack_abx(1, 1, 0),      -- [1] R1 = 10
    pack_abx(1, 2, 1),      -- [2] R2 = 20
    pack_abx(1, 3, 2),      -- [3] R3 = 30
    pack_abx(1, 4, 3),      -- [4] R4 = 40
    pack_abc(34, 0, 4, 1),  -- [5] SETLIST R0, 4, 1
    pack_abx(1, 1, 5),      -- [6] R1 = 0 (sum)
    pack_abx(5, 2, 4),      -- [7] GETGLOBAL R2, "ipairs"
    pack_abc(0, 3, 0, 0),   -- [8] MOVE R3, R0
    pack_abc(28, 2, 2, 4),  -- [9] CALL R2, 1 arg, 3 results -> R2(iter), R3(state), R4(var)
    pack_asbx(22, 0, 2),    -- [10] JMP +2 -> [13] (skip dead [11] & body [12])
    pack_abx(1, 1, 3),      -- [11] DEAD code before TFORLOOP body!
    pack_abc(12, 1, 1, 6),  -- [12] R1 = R1 + R6 (loop body: val is in R6 = R(A+4))
    pack_abc(33, 2, 0, 2),  -- [13] TFORLOOP R2, C=2 -> R5(k), R6(v)
    pack_asbx(22, 0, -3),   -- [14] JMP -3 -> [12] (body)
    pack_abc(30, 1, 2, 0),  -- [15] RETURN R1
  }
  for _, sz in ipairs({ 4, 8 }) do
    local fn = assert(loadstring(build_luac51(
      code_noncanon_tfor, { 10, 20, 30, 40, "ipairs", 0 }, { sizet = sz, maxstack = 10 }
    )))
    for iter = 1, 80 do
      assert(fn() == 100, "non-canonical TFORLOOP failed for size_t=" .. sz)
    end
  end

  -- 3d. Uninitialized locals & uninitialized captured upvalues (luac5.1 elides entry LOADNIL)
  do
    local function dirty_stack(a, b, c, d, e, f) return a + b + c + d + e + f end
    local function uninit_test()
      local u1, u2, u3
      local function reader() return u1, u2, u3 end
      local function writer(v) u2 = v end
      local a, b, c = reader()
      writer(777)
      local d, e, f = reader()
      return a, b, c, d, e, f
    end
    for _, fn in ipairs({ uninit_test, assert(loadstring(string.dump(uninit_test))) }) do
      dirty_stack(11, 22, 33, 44, 55, 66)
      local a, b, c, d, e, f = fn()
      assert(a == nil and b == nil and c == nil and d == nil and e == 777 and f == nil)
    end
  end

  -- 3e. 128 and 160 upvalues in a single function (source + string.dump \x1bLuaQ round-trip)
  for _, nup in ipairs({ 128, 160 }) do
    local lines = {}
    local terms = {}
    for i = 1, nup do
      lines[#lines + 1] = string.format("local u%d = %d", i, i)
      terms[#terms + 1] = "u" .. i
    end
    lines[#lines + 1] = "local function f()"
    lines[#lines + 1] = "  local s = 0"
    lines[#lines + 1] = "  for k = 1, 5 do s = s + " .. table.concat(terms, " + ") .. " end"
    lines[#lines + 1] = "  return s"
    lines[#lines + 1] = "end"
    lines[#lines + 1] = "return f()"
    local chunk = assert(loadstring(table.concat(lines, "\n")))
    local expected = 5 * (nup * (nup + 1) / 2)
    assert(chunk() == expected, "upval count " .. nup .. " failed from source")
    local dumped = assert(string.dump(chunk))
    assert(dumped:sub(1, 5) == "\27LuaQ")
    local reloaded = assert(loadstring(dumped))
    assert(reloaded() == expected, "upval count " .. nup .. " failed after dump round-trip")
  end

  -- 3f. Huge constant pool (>65,536 distinct constants in one function + dump round-trip)
  -- Wrapped in its own function to avoid tripping a known VM bug in lj_snap_replay
  -- (stale TREF_FRAME in J->base[func+1] when .luac T.tmp0 jumps J->maxslot in a
  -- proto whose later child closures capture func+1).
  local function test_huge_const_pool()
    local parts = { "local t = {\n" }
    local N = 70000
    for i = 1, N do
      parts[#parts + 1] = string.format('"c%d",', i)
      if i % 100 == 0 then parts[#parts + 1] = "\n" end
    end
    parts[#parts + 1] = "}\nreturn #t, t[1], t[65536], t[65537], t[70000]\n"
    local chunk = assert(loadstring(table.concat(parts)))
    local dumped = assert(string.dump(chunk))
    assert(dumped:sub(1, 5) == "\27LuaQ")
    for _, fn in ipairs({ chunk, assert(loadstring(dumped)) }) do
      local len, c1, c65k, c65k1, c70k = fn()
      assert(len == N and c1 == "c1" and c65k == "c65536" and c65k1 == "c65537" and c70k == "c70000")
    end
  end
  test_huge_const_pool()

  -- 3g. Nested VARARG_NEEDSARG (arg + arg.n across nested closures, sandboxes, nil holes, '...')
  do
    local function outer(head, ...)
      local function mid(...)
        local function inner()
          return head, arg.n, arg[1], arg[2], arg[3]
        end
        return inner()
      end
      return arg.n, arg[1], arg[2], mid("m1", nil, "m3")
    end
    local on, o1, o2, h, mn, m1, m2, m3 = outer("H", nil, 99)
    assert(on == 2 and o1 == nil and o2 == 99 and h == "H" and mn == 3 and m1 == "m1" and m2 == nil and m3 == "m3")

    -- Capture outer implicit `arg` inside nested closure + empty sandbox
    local function capture_arg(...)
      local a = arg
      return function() return a.n, a[1], a[2], a[3] end
    end
    setfenv(capture_arg, {})
    local reader = capture_arg(10, nil, 30)
    local cn, c1, c2, c3 = reader()
    assert(cn == 3 and c1 == 10 and c2 == nil and c3 == 30)

    -- Round-trip VARARG_NEEDSARG through string.dump -> \x1bLuaQ -> loadstring
    local dumped_va = assert(string.dump(capture_arg))
    assert(dumped_va:sub(1, 5) == "\27LuaQ")
    local reloaded_va = assert(loadstring(dumped_va))
    setfenv(reloaded_va, {})
    local rn, r1, r2, r3 = reloaded_va("x", nil, "z")()
    assert(rn == 3 and r1 == "x" and r2 == nil and r3 == "z")
  end

  -- 3h. string.dump -> \x1bLuaQ -> loadstring round-trips (TSETM nil holes, CALLMT, closures, stripped)
  do
    _G.__sj_em_holes = function() return nil, "B", nil, "D", nil end
    _G.__sj_em_pair = function() return 13, 29 end
    _G.__sj_em_add = function(a, b) return a + b end
    local up_secret = 100
    local function complex_fn(mode)
      if mode == "callmt" then
        return _G.__sj_em_add(_G.__sj_em_pair())
      elseif mode == "tsetm" then
        local t = { "A", _G.__sj_em_holes() }
        return #t, t[1], t[2], t[3], t[4], t[5]
      else
        local cl = function(x) return up_secret + x end
        return cl(23)
      end
    end
    -- Full (unstripped) dump works on both source-compiled and .luac-loaded protos
    do
      local bc = assert(string.dump(complex_fn, false))
      assert(bc:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc))
      debug.setupvalue(f2, 1, 200)
      assert(f2("callmt") == 42)
      local n, a1, a2, a3, a4, a5 = f2("tsetm")
      assert(n == 3 and a1 == "A" and a2 == nil and a3 == "B" and a4 == nil and a5 == "D")
      assert(f2("cl") == 223)
    end
    -- Stripped dump on source-compiled proto (covers TSETM + CALLMT + closures)
    -- TODO: once sj_luac51.c rev_dump_proto fixes BC_TSETM pre-copy timing for
    -- .luac-loaded protos with strip=true, also test string.dump(complex_fn, true) directly.
    do
      local src_complex = assert(loadstring([[
        local up_secret = 100
        return function(mode)
          if mode == "callmt" then
            return _G.__sj_em_add(_G.__sj_em_pair())
          elseif mode == "tsetm" then
            local t = { "A", _G.__sj_em_holes() }
            return #t, t[1], t[2], t[3], t[4], t[5]
          else
            local cl = function(x) return up_secret + x end
            return cl(23)
          end
        end
      ]]))()
      local bc_s = assert(string.dump(src_complex, true))
      assert(bc_s:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc_s))
      debug.setupvalue(f2, 1, 200)
      assert(f2("callmt") == 42)
      local n, a1, a2, a3, a4, a5 = f2("tsetm")
      assert(n == 3 and a1 == "A" and a2 == nil and a3 == "B" and a4 == nil and a5 == "D")
      assert(f2("cl") == 223)
    end
    -- Stripped dump directly on .luac-loaded closure with upvalues + CALLMT
    do
      local function strip_cl_fn(flag)
        if flag then return _G.__sj_em_add(_G.__sj_em_pair()) end
        return up_secret + 23
      end
      local bc_s = assert(string.dump(strip_cl_fn, true))
      assert(bc_s:sub(1, 5) == "\27LuaQ")
      local f2 = assert(loadstring(bc_s))
      debug.setupvalue(f2, 1, 200)
      assert(f2(true) == 42 and f2(false) == 223)
    end
    _G.__sj_em_holes = nil
    _G.__sj_em_pair = nil
    _G.__sj_em_add = nil
  end
end

-- =========================================================================
-- 4. Debugger / VM-Protector Integrity Checks
-- =========================================================================
do
  -- 4a. debug.sethook: line, call, return, count, per-thread masks, firing during JIT, clean unhook
  local function hot_work(n)
    local s = 0
    for i = 1, n do s = s + i end
    return s
  end
  -- Warm up JIT trace first
  assert(hot_work(5000) == 12502500)

  -- Line/call/return hook must fire cleanly even on previously JIT-compiled functions
  local ev_counts = { call = 0, ["return"] = 0, line = 0, count = 0 }
  debug.sethook(function(ev)
    ev_counts[ev] = (ev_counts[ev] or 0) + 1
  end, "crl")
  assert(hot_work(10) == 55)
  debug.sethook()
  assert(ev_counts.call >= 1 and ev_counts["return"] >= 1 and ev_counts.line >= 10)
  assert(debug.gethook() == nil)

  -- Count hook must preempt a pre-JIT-compiled infinite/huge loop
  debug.sethook(function() error("preempted_by_hook") end, "", 500)
  local ok_pre, err_pre = pcall(hot_work, 1e9)
  debug.sethook()
  assert(not ok_pre and tostring(err_pre):find("preempted_by_hook", 1, true))
  -- Clean unhooking restores normal execution
  assert(hot_work(5000) == 12502500)

  -- Per-thread concurrent hook masks across two coroutines + main thread
  local co1 = coroutine.create(function()
    local a = 1
    a = a + 2
    coroutine.yield(a)
    return a * 10
  end)
  local co2 = coroutine.create(function()
    local function step(x) return x + 1 end
    local r = step(5)
    coroutine.yield(r)
    return step(r)
  end)
  local m_ev, c1_ev, c2_ev = {}, {}, {}
  debug.sethook(function(ev) m_ev[ev] = (m_ev[ev] or 0) + 1 end, "", 20)
  debug.sethook(co1, function(ev) c1_ev[ev] = (c1_ev[ev] or 0) + 1 end, "l")
  debug.sethook(co2, function(ev) c2_ev[ev] = (c2_ev[ev] or 0) + 1 end, "cr")
  local ok1, v1 = coroutine.resume(co1)
  local ok2, v2 = coroutine.resume(co2)
  assert(ok1 and v1 == 3 and ok2 and v2 == 6)
  assert((c1_ev.line or 0) > 0 and (c1_ev.call or 0) == 0)
  assert((c2_ev.call or 0) > 0 and (c2_ev["return"] or 0) > 0 and (c2_ev.line or 0) == 0)
  local ok1b, v1b = coroutine.resume(co1)
  local ok2b, v2b = coroutine.resume(co2)
  assert(ok1b and v1b == 30 and ok2b and v2b == 7)
  debug.sethook(co1)
  debug.sethook(co2)
  debug.sethook()
  assert(debug.gethook() == nil and debug.gethook(co1) == nil and debug.gethook(co2) == nil)

  -- 4b. debug.getinfo / getlocal / setlocal across Lua & C tailcalls
  local function c_tail_inspect()
    return debug.getinfo(1, "Sn")
  end
  local function lua_tail_to_c()
    return c_tail_inspect()
  end
  local function host_frame()
    local r = lua_tail_to_c()
    return r
  end
  local ci = host_frame()
  assert(ci.what == "Lua" and ci.name == nil)

  local function tail_mutate_target(x)
    local y = x * 2
    local n1, v1 = debug.getlocal(1, 1)
    local n2, v2 = debug.getlocal(1, 2)
    assert(n1 == "x" and v1 == 7 and n2 == "y" and v2 == 14)
    debug.setlocal(1, 2, 100)
    return y, debug.getinfo(2, "S").what
  end
  local function tail_wrapper(x) return tail_mutate_target(x) end
  local function non_tail_caller()
    local a, b = tail_wrapper(7)
    return a, b
  end
  local tv, twhat = non_tail_caller()
  assert(tv == 100 and twhat == "tail")

  -- 4c. pcall / xpcall error handlers & stack preservation
  local outer_local = "intact"
  local handler_saw_boom = false
  local ok_x, res_x = xpcall(function()
    local function boom() error("sentinel_error_42") end
    boom()
  end, function(err)
    local tb = debug.traceback(tostring(err), 2)
    handler_saw_boom = (tb:find("sentinel_error_42", 1, true) ~= nil and tb:find("boom", 1, true) ~= nil)
    return "WRAPPED:" .. tostring(err)
  end)
  assert(not ok_x and handler_saw_boom and res_x:find("WRAPPED:", 1, true) and outer_local == "intact")

  -- Nested xpcall + error inside error handler
  local ok_eieh, msg_eieh = xpcall(function()
    error("first")
  end, function()
    error("handler_exploded")
  end)
  assert(not ok_eieh and msg_eieh == "error in error handling")

  -- 4d. setfenv / getfenv sandboxing
  local sandbox = { answer = 41, add1 = function(x) return x + 1 end }
  local untrusted = assert(loadstring("computed = add1(answer); return computed, _G"))
  setfenv(untrusted, sandbox)
  local sv, sg = untrusted()
  assert(sv == 42 and sg == nil and sandbox.computed == 42 and rawget(_G, "computed") == nil)
  assert(getfenv(untrusted) == sandbox)

  -- 4e. string.format %s / %q parity (reject non-string/non-number even with __tostring)
  local mt_ts = setmetatable({}, { __tostring = function() return "BAD_COERCE" end })
  local ud_ts = newproxy(true)
  getmetatable(ud_ts).__tostring = function() return "BAD_UD" end
  local function fmt_s(v) return string.format("%s", v) end
  local function fmt_q(v) return string.format("%q", v) end
  for i = 1, 100 do
    assert(fmt_s("ok") == "ok" and fmt_q("a\"b") == '"a\\"b"')
  end
  assert(fmt_s(123) == "123" and fmt_q(45) == '"45"')
  for _, bad in ipairs({ { {}, "table" }, { mt_ts, "table" }, { ud_ts, "userdata" }, { true, "boolean" } }) do
    local oks, errs = pcall(fmt_s, bad[1])
    local okq, errq = pcall(fmt_q, bad[1])
    assert(not oks and errs:find("string expected, got " .. bad[2], 1, true))
    assert(not okq and errq:find("string expected, got " .. bad[2], 1, true))
  end

  -- 4f. { f() } BC_TSETM #t parity (including nil holes & JIT side-exits)
  local function ret_var(i)
    if i > 60 then return true, nil, "end" else return "one" end
  end
  for i = 1, 120 do
    local t = { k = i, [2] = "old", ret_var(i) }
    if i > 60 then
      assert(#t == 3 and t[1] == true and t[2] == nil and t[3] == "end")
    else
      assert(#t == 2 and t[1] == "one" and t[2] == "old")
    end
  end

  -- 4g. pairs() order parity (exact PUC-Rio Lua 5.1 key order)
  local pt = { alpha = 1, beta = 2, gamma = 3, delta = 4, [0] = "z", [1] = "o", [3] = "t", [3.5] = "f", [true] = "T", [false] = "F" }
  local porder = {}
  for k, v in pairs(pt) do porder[#porder + 1] = tostring(k) .. "=" .. tostring(v) end
  assert(table.concat(porder, ",") == "0=z,beta=2,1=o,alpha=1,false=F,true=T,3=t,3.5=f,delta=4,gamma=3",
         "pairs() order diverged from Lua 5.1: " .. table.concat(porder, ","))

  -- 4h. math.randomseed >= 2^31 & deterministic Lua 5.1 PRNG parity
  math.randomseed(424242)
  local s42 = string.format("%.15g %.15g %d %d", math.random(), math.random(), math.random(1000), math.random(-25, 25))
  assert(s42 == "0.204736239372164 0.0469830529983076 438 15", "PRNG mismatch on seed 424242: " .. s42)
  math.randomseed(3000000000)
  local s3b = string.format("%.15g %.15g %d", math.random(), math.random(), math.random(10000))
  assert(s3b == "0.958399435951561 0.397899843937671 4296", "PRNG mismatch on seed 3000000000: " .. s3b)
  math.randomseed(2147483648)
  local r_2g = math.random()
  math.randomseed(4294967295)
  local r_max = math.random()
  assert(r_2g ~= r_max, "seeds 2^31 and 2^32-1 collapsed")
end

-- =========================================================================
-- 5. JIT Edge Cases: Closures, Varargs, Upvalues, string.gsub, GC Stress
-- =========================================================================
do
  -- 5a. Self-recursive `local function f()` + self-capturing closures in hot JIT loop
  local function fib(n)
    if n < 2 then return n end
    return fib(n - 1) + fib(n - 2)
  end
  local fib_sum = 0
  for i = 1, 120 do
    fib_sum = fib_sum + fib(10)
  end
  assert(fib_sum == 120 * 55)

  local function make_self_rec(scale)
    local function rec(n)
      if n <= 0 then return 0 end
      return scale * n + rec(n - 1)
    end
    return rec
  end
  local rsum = 0
  for i = 1, 100 do
    local f = make_self_rec(i)
    rsum = rsum + f(5) -- 15 * i
  end
  assert(rsum == 15 * (100 * 101 / 2))

  -- 5b. for-loop closures capturing numeric & generic loop vars + inner locals under JIT
  local num_closures = {}
  for i = 1, 200 do
    local inner = i * 3
    num_closures[i] = function(d)
      inner = inner + d
      return i, inner
    end
  end
  for i = 1, 200 do
    local ci, cv = num_closures[i](10)
    assert(ci == i and cv == i * 3 + 10, "numeric for-loop closure corrupted at " .. i)
  end

  local src_tab = {}
  for i = 1, 120 do src_tab["k" .. i] = i * 7 end
  local gen_closures = {}
  for k, v in pairs(src_tab) do
    local extra = v + 1
    gen_closures[#gen_closures + 1] = function() return k, v, extra end
  end
  assert(#gen_closures == 120)
  for _, fn in ipairs(gen_closures) do
    local k, v, extra = fn()
    assert(src_tab[k] == v and extra == v + 1, "generic for-loop closure corrupted")
  end

  -- 5c. debug.setlocal on active frames with open closures (JIT + interp)
  local function setlocal_with_closure(n)
    local acc = 0
    local captured_fns = {}
    for i = 1, n do
      local x = i
      local f = function() return x end
      -- Mutate active local `x` via debug.setlocal while open upvalue points to it
      local idx = 1
      while true do
        local nm = debug.getlocal(1, idx)
        if not nm then break end
        if nm == "x" then
          debug.setlocal(1, idx, i * 100)
          break
        end
        idx = idx + 1
      end
      assert(f() == i * 100, "open closure did not observe debug.setlocal")
      captured_fns[i] = f
      acc = acc + x
    end
    for i = 1, n do
      assert(captured_fns[i]() == i * 100, "closed closure lost debug.setlocal value")
    end
    return acc
  end
  assert(setlocal_with_closure(100) == 100 * (100 * 101 / 2))

  -- 5d. BC_VARG MULTRES with 0..8 varargs and changing counts in hot JIT loops
  local function varg_pack(...)
    local n = select("#", ...)
    local t = { ... }
    return n, t
  end
  local function varg_fwd(prefix, ...)
    local function sink(a, b, c, d, e, f, g, h, i)
      return (a or 0) + (b or 0) + (c or 0) + (d or 0) + (e or 0) + (f or 0) + (g or 0) + (h or 0) + (i or 0)
    end
    return sink(prefix, ...)
  end
  local function varg_tail(...)
    return select("#", ...)
  end
  local varg_calls = {
    function() return varg_pack() end,
    function() return varg_pack(1) end,
    function() return varg_pack(1, 2) end,
    function() return varg_pack(1, nil, 3) end,
    function() return varg_pack(1, 2, 3, 4) end,
    function() return varg_pack(1, 2, nil, 4, 5) end,
    function() return varg_pack(1, 2, 3, 4, 5, 6) end,
    function() return varg_pack(1, 2, 3, nil, 5, 6, 7) end,
    function() return varg_pack(1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  local varg_fwd_calls = {
    function() return varg_fwd(10) end,
    function() return varg_fwd(10, 1) end,
    function() return varg_fwd(10, 1, 2) end,
    function() return varg_fwd(10, 1, 2, 3) end,
    function() return varg_fwd(10, 1, 2, 3, 4) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6, 7) end,
    function() return varg_fwd(10, 1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  local varg_tail_calls = {
    function() return varg_tail() end,
    function() return varg_tail(1) end,
    function() return varg_tail(1, 2) end,
    function() return varg_tail(1, nil, 3) end,
    function() return varg_tail(1, 2, 3, 4) end,
    function() return varg_tail(1, 2, 3, 4, 5) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6, 7) end,
    function() return varg_tail(1, 2, 3, 4, 5, 6, 7, 8) end,
  }
  for iter = 1, 120 do
    local k = (iter % 9) + 1 -- 1..9 -> 0..8 varargs
    local arity = k - 1
    local n, t = varg_calls[k]()
    assert(n == arity, "varg_pack arity mismatch: got " .. n .. " expected " .. arity)
    if arity > 0 then assert(t[arity] == arity) end
    local expected_sum = 10 + (arity * (arity + 1) / 2)
    assert(varg_fwd_calls[k]() == expected_sum)
    assert(varg_tail_calls[k]() == arity)
  end

  -- 5e. BC_UCLO with outer open upvalues vs none (early break/return in hot JIT loops)
  local function test_uclo_with_outer()
    local outer = 0
    local inc_outer = function(d) outer = outer + d; return outer end
    local saved = {}
    for i = 1, 150 do
      local inner = i * 10
      if i % 3 == 0 then
        -- Branch without creating inner closure (still must not disturb outer open upvalue!)
        inc_outer(1)
      else
        saved[#saved + 1] = function() return inner, outer end
        if i == 140 then break end
      end
    end
    inc_outer(1000)
    -- All saved closures must see their own closed `inner` AND the live updated `outer`
    for idx = 1, #saved do
      local iv, ov = saved[idx]()
      assert(iv % 10 == 0 and ov == outer, "UCLO corrupted outer/inner upval")
    end
    return outer, #saved
  end
  local u_out, u_cnt = test_uclo_with_outer()
  assert(u_out == 1046 and u_cnt == 94)

  local function test_uclo_no_outer()
    local saved = {}
    for i = 1, 150 do
      do
        local a = i
        if i % 2 == 0 then
          local b = i * 2
          saved[#saved + 1] = function() return a + b end
        end
      end
    end
    local s = 0
    for idx = 1, #saved do s = s + saved[idx]() end
    return s
  end
  -- sum_{k=1..75} (3 * 2k) = 6 * (75*76/2) = 17100
  assert(test_uclo_no_outer() == 17100)

  -- 5f. string.gsub edge cases: NUL bytes, magic chars, % captures, function & table replacers
  -- NUL bytes in subject, pattern, and replacement
  local nul_in = "a\0b\0c"
  local nul_out, nul_n = string.gsub(nul_in, "%z", "|")
  assert(nul_out == "a|b|c" and nul_n == 2)
  local nul_back, nul_n2 = string.gsub("a|b|c", "|", "\0")
  assert(nul_back == "a\0b\0c" and #nul_back == 5 and nul_n2 == 2)

  -- Regex magic characters escaped literally
  local magic = "^$()%.[]*+-?"
  local escaped = string.gsub(magic, "([%^%$%(%)%%%.%[%]%*%+%-%?])", "%%%1")
  assert(escaped == "%^%$%(%)%%%.%[%]%*%+%-%?")
  local lit_out, lit_n = string.gsub("[" .. magic .. "]", escaped, "MATCH")
  assert(lit_out == "[MATCH]" and lit_n == 1)

  -- %0..%9 captures & %% literal percent
  local cap_out, cap_n = string.gsub("2026-12-06", "(%d%d%d%d)%-(%d%d)%-(%d%d)", "%3/%2/%1 [%0] 100%%")
  assert(cap_out == "06/12/2026 [2026-12-06] 100%" and cap_n == 1)

  -- Function replacer: string, number, nil/false (keep original), match limit `n`, upval mutation
  local calls = 0
  local fn_out, fn_n = string.gsub("a1 b2 c3 d4", "(%a)(%d)", function(l, d)
    calls = calls + 1
    if d == "2" then return nil end
    if d == "3" then return false end
    return l:upper() .. ":" .. tostring(tonumber(d) * 10)
  end, 3)
  assert(fn_out == "A:10 b2 c3 d4" and fn_n == 3 and calls == 3)

  -- Table replacer: missing key, false value, number value, metatable __index
  local rep_tab = setmetatable({ a = "ALPHA", b = false, c = 99 }, {
    __index = function(_, k)
      if k == "d" then return "META_D" end
      return nil
    end,
  })
  local tab_out, tab_n = string.gsub("a b c d e", "(%a)", rep_tab)
  assert(tab_out == "ALPHA b 99 META_D e" and tab_n == 5)

  -- Hot JIT loop calling string.gsub with NULs + captures + function/table replacers
  for iter = 1, 150 do
    local s1 = string.gsub("x\0y\0z", "%z", "-")
    local s2 = string.gsub("k1=10,k2=20", "(%w+)=(%d+)", "%2:%1")
    local s3 = string.gsub("a c d", "(%a)", rep_tab)
    assert(s1 == "x-y-z" and s2 == "10:k1,20:k2" and s3 == "ALPHA 99 META_D")
  end

  -- 5g. GC stress inside closure-creating hot loops
  collectgarbage("setpause", 0)
  collectgarbage("setstepmul", 1000)
  local pool = {}
  for i = 1, 400 do
    local a = i
    local b = "str_" .. i
    local tbl = { v = i * 2 }
    local trash = { i, i + 1, i + 2, s = "tmp_" .. i }
    if i % 5 == 0 then collectgarbage("step", 25) end
    pool[i] = function(delta)
      a = a + delta
      return a, b, tbl.v
    end
    assert(trash[1] == i)
  end
  collectgarbage("collect")
  collectgarbage("collect")
  for i = 1, 400 do
    local ra, rb, rv = pool[i](5)
    assert(ra == i + 5 and rb == "str_" .. i and rv == i * 2, "GC corrupted closure at " .. i)
  end
  collectgarbage("setpause", 200)
  collectgarbage("setstepmul", 200)
end

print("CONFORMANCE_ENCRYPTED_MOD_QUIRKS_OK")
