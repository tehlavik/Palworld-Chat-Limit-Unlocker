local MOD_NAME = "ChatLimitUnlock"
local PREFIX = "[" .. MOD_NAME .. ".Diagnostics] "

local function log(message)
    print(PREFIX .. tostring(message) .. "\n")
end

local function safeString(value)
    local ok, result = pcall(function()
        if value == nil then return "<nil>" end
        if type(value) == "string" or type(value) == "number" or type(value) == "boolean" then
            return tostring(value)
        end
        if value.ToString then return value:ToString() end
        return tostring(value)
    end)
    return ok and result or "<unreadable>"
end

local function readFText(value)
    local ok, result = pcall(function() return value:get():ToString() end)
    if ok then return result end
    return nil, tostring(result)
end

local function readChatStruct(value)
    local ok, result = pcall(function() return value:get().Message:ToString() end)
    if ok then return result end
    return nil, tostring(result)
end

local function utf8Length(s)
    if utf8 and utf8.len then
        local ok, count = pcall(utf8.len, s)
        if ok and count then return count end
    end
    return #s
end

local function report(label, value, kind)
    local message, err
    if kind == "ftext" then message, err = readFText(value)
    else message, err = readChatStruct(value) end
    if message then
        log(label .. ": length=" .. tostring(utf8Length(message)) .. " (UTF-8 bytes=" .. #message .. ")")
    else
        log(label .. " READ ERROR: " .. tostring(err))
    end
end

local function install(path, callback, label)
    local ok, err = pcall(RegisterHook, path, callback)
    if ok then log("Hook registered: " .. label)
    else log("Hook registration FAILED: " .. label .. ": " .. tostring(err)) end
end

log("Read-only chat diagnostics enabled. Message contents are not logged or modified.")

install("/Script/Pal.PalPlayerState:EnterChat",
    function(Context, Msg, Category)
        report("EnterChat", Msg, "ftext")
        log("EnterChat category=" .. safeString(Category))
    end, "PalPlayerState.EnterChat")

install("/Script/Pal.PalPlayerController:EnterChat_Receive",
    function(Context, Message, Category)
        report("EnterChat_Receive", Message, "ftext")
        log("EnterChat_Receive category=" .. safeString(Category))
    end, "PalPlayerController.EnterChat_Receive")

install("/Script/Pal.PalGameStateInGame:BroadcastChatMessage",
    function(Context, Message, Category)
        report("BroadcastChatMessage", Message, "struct")
        log("BroadcastChatMessage category=" .. safeString(Category))
    end, "PalGameStateInGame.BroadcastChatMessage")

install("/Script/Pal.PalChatFilteringWaiter:OnReceivedWordFilteringResult",
    function(Context, ResponseBody, bResponseOK, ResponseCode)
        log("OnReceivedWordFilteringResult fired; responseOK=" .. safeString(bResponseOK) ..
            " responseCode=" .. safeString(ResponseCode))
        local ok, message = pcall(function()
            return Context:get().ChatData.Message:ToString()
        end)
        if ok then
            log("Filtering waiter message length=" .. tostring(utf8Length(message)) ..
                " (UTF-8 bytes=" .. #message .. ")")
        else
            log("Filtering waiter read failed: " .. tostring(message))
        end
    end, "PalChatFilteringWaiter.OnReceivedWordFilteringResult")

install("/Script/Pal.PalUIChat:OnReceivedChat",
    function(Context, Message)
        report("OnReceivedChat", Message, "struct")
    end, "PalUIChat.OnReceivedChat")

install("/Script/Pal.PalUIChat:OnFilteredChat",
    function(Context, Waiter, Message)
        report("OnFilteredChat", Message, "struct")
    end, "PalUIChat.OnFilteredChat")

log("Diagnostic hook setup finished.")
