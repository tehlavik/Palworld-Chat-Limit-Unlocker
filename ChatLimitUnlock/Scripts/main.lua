local MOD_NAME = "ChatLimitUnlock"
local HELPER_MODULE_NAME = "ChatLimitUnlock"
local EXPECTED_SUFFIX = "\\chatlimitunlock\\scripts\\chatlimitunlock.dll"
local SENTINEL = {}

local function log(message)
    print(string.format("[%s] %s\n", MOD_NAME, tostring(message)))
end

local function readConfig()
    local cfg = {
        ChatLimit = 128,
        NativeDiagnostics = false,
        ChatDiagnostics = false,
        VerboseLogging = false
    }

    local path = debug.getinfo(1, "S").source
    if path:sub(1, 1) == "@" then path = path:sub(2) end
    path = path:gsub("[/\\]main%.lua$", "")
    local file, err = io.open(path .. "\\config.txt", "r")
    if not file then
        log("config.txt unavailable; using defaults (ChatLimit=128): " .. tostring(err))
        return cfg
    end

    local seen = {}
    for line in file:lines() do
        line = line:gsub("%s*[#;].*$", "")
        local key, value = line:match("^%s*([%w_]+)%s*=%s*(.-)%s*$")
        if key and value ~= "" then
            if seen[key] then
                log("Duplicate config key '" .. key .. "'; resetting that setting to its default.")
                if key == "ChatLimit" then cfg.ChatLimit = 128
                elseif key == "NativeDiagnostics" or key == "ChatDiagnostics" or key == "VerboseLogging" then
                    cfg[key] = false
                end
            else
                seen[key] = true
                if key == "ChatLimit" then
                    local n = tonumber(value)
                    if n and n == math.floor(n) and n >= 1 and n <= 65535 then
                        cfg.ChatLimit = n
                    else log("Invalid ChatLimit; using 128.") end
                elseif key == "NativeDiagnostics" or key == "ChatDiagnostics" or key == "VerboseLogging" then
                    local v = value:lower()
                    if v == "true" or v == "1" or v == "yes" or v == "on" then cfg[key] = true
                    elseif v == "false" or v == "0" or v == "no" or v == "off" then cfg[key] = false
                    else log("Invalid boolean for " .. key .. "; using false.") end
                end
            end
        end
    end
    file:close()
    return cfg
end

local config = readConfig()
log("Configuration: ChatLimit=" .. config.ChatLimit ..
    ", NativeDiagnostics=" .. tostring(config.NativeDiagnostics) ..
    ", ChatDiagnostics=" .. tostring(config.ChatDiagnostics) ..
    ", VerboseLogging=" .. tostring(config.VerboseLogging))

if config.ChatDiagnostics then
    local source = debug.getinfo(1, "S").source
    if source:sub(1, 1) == "@" then source = source:sub(2) end
    local folder = source:gsub("[/\\]main%.lua$", "")
    local diagnosticPath = folder .. "\\Diagnostics.lua"
    local chunk, loadError = loadfile(diagnosticPath)
    if chunk then
        local ok, runError = pcall(chunk)
        if not ok then log("Diagnostics.lua failed: " .. tostring(runError)) end
    else log("Diagnostics.lua unavailable: " .. tostring(loadError)) end
end

local function load_export(path, name)
    local ok, fn, err = pcall(package.loadlib, path, name)
    if not ok then return nil, tostring(fn) end
    if type(fn) ~= "function" then return nil, tostring(err or "export not found") end
    return fn, nil
end

local function call_boolean_export(fn)
    if type(fn) ~= "function" then return false, "native function unavailable" end
    local ok, value = pcall(fn, SENTINEL)
    if not ok then return false, tostring(value) end
    return rawequal(value, SENTINEL), nil
end

if type(package) ~= "table" or type(package.searchpath) ~= "function" or
   type(package.loadlib) ~= "function" then
    log("Lua package.searchpath/package.loadlib is unavailable")
    return
end

local searchOk, path, searchError = pcall(package.searchpath, HELPER_MODULE_NAME, package.cpath)
if not searchOk or not path then
    log("Native helper not found: " .. tostring(searchOk and searchError or path))
    return
end

local normalized = path:gsub("/", "\\"):lower()
if normalized:sub(-#EXPECTED_SUFFIX) ~= EXPECTED_SUFFIX then
    log("Refusing helper outside expected mod directory: " .. path)
    return
end

local apply, applyError = load_export(path, "chat_limit_apply")
local status, statusError = load_export(path, "chat_limit_status")
local restore, restoreError = load_export(path, "chat_limit_restore")
if not apply or not status or not restore then
    log("Native bridge load failed: " .. tostring(applyError or statusError or restoreError))
    return
end

log("Native helper loaded; applying configured limit.")
local applied, applyCallError = call_boolean_export(apply)
local active, statusCallError = call_boolean_export(status)

if applied and active then
    log("PATCH ACTIVE: native patch reports all three sites applied.")
else
    log("PATCH NOT ACTIVE. See ChatLimitUnlock.native.log beside the DLL.")
    if applyCallError then log("Apply error: " .. applyCallError) end
    if statusCallError then log("Status error: " .. statusCallError) end
end

_G.ChatLimitUnlock = {
    restore = function()
        local ok, err = call_boolean_export(restore)
        log(ok and "Original 128-character limits restored." or
            ("Restore refused or failed." .. (err and (" " .. err) or "")))
        return ok
    end,
    isActive = function()
        local ok, err = call_boolean_export(status)
        if err then log("Status query failed: " .. err) end
        return ok
    end
}
