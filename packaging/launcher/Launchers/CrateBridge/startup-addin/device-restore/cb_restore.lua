-- cb_restore: user-space Lua device script that restores Cratebridge Places
-- automatically on cold boot without touching read-only / or /etc.
-- MPC's Lua VM sets io=nil, os=nil; package.loadlib is available.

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
    if not package or type(package.loadlib) ~= "function" then
        return "no-loadlib"
    end
    local mod = find_module()
    if not mod then
        return "no-module"
    end
    local fn = package.loadlib(mod, "cb_restore_check")
    if type(fn) ~= "function" then
        return "load-failed"
    end
    pcall(fn)
    return "ok"
end

try_restore()

if cb_restore ~= nil then
    function cb_restore.OnLoad()
        return try_restore()
    end
    function cb_restore.OnUnload()
    end
end

return "cratebridge-restore-registered"
