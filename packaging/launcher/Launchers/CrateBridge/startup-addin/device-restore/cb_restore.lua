-- cb_restore: user-space Lua device script that restores Cratebridge Places
-- automatically on cold boot without touching read-only / or /etc.
-- MPC's Lua VM sets io=nil, os=nil; package.loadlib is available.

local function log(msg)
    if print then pcall(print, "[cb-restore] " .. tostring(msg)) end
end

log("script loaded")

local function find_module()
    if debug and debug.getinfo then
        local src = debug.getinfo(1, "S").source
        if src and src:sub(1, 1) == "@" then
            local dir = src:sub(2):match("(.*/)")
            if dir then return dir .. "cb_restore.so" end
        end
    end
    for _, root in ipairs({"/storage", "/nvme", "/sdcard"}) do
        local path = root .. "/MPC Documents/Devices/CrateBridge Restore/cb_restore.so"
        local f = package.loadlib(path, "*")
        if f then return path end
    end
    return nil
end

local function try_restore()
    log("try_restore start")
    if not package or type(package.loadlib) ~= "function" then
        return "no-loadlib"
    end
    local mod = find_module()
    log("module path: " .. tostring(mod))
    if not mod then
        return "no-module"
    end
    local fn, err1, err2 = package.loadlib(mod, "cb_restore_check")
    log("loadlib: fn=" .. tostring(fn) .. " err1=" .. tostring(err1) .. " err2=" .. tostring(err2))
    if type(fn) ~= "function" then
        return "load-failed: " .. tostring(err1) .. " / " .. tostring(err2)
    end
    log("calling cb_restore_check")
    local ok, val = pcall(fn)
    log("result: ok=" .. tostring(ok) .. " val=" .. tostring(val))
    return ok and "ok" or ("pcall-failed: " .. tostring(val))
end

local direct = try_restore()
log("direct: " .. tostring(direct))

if cb_restore ~= nil then
    log("registering OnLoad/OnUnload")
    function cb_restore.OnLoad()
        log("OnLoad")
        return try_restore()
    end
    function cb_restore.OnUnload()
        log("OnUnload")
    end
end

return "cratebridge-restore-registered"
