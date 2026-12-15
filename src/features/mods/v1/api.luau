local native = _bindings
_bindings = nil
local hostInput, hostAudio, hostUi = input, audio, ui
local modules, loaded, loading = _modules, {}, {}
_modules = nil
function require(path)
    local loader = modules[path]
    assert(loader, "no such module in scripts/: " .. tostring(path))
    if loaded[path] ~= nil then return loaded[path] end
    assert(not loading[path], "cyclic require: " .. path)
    loading[path] = true
    local ok, value = pcall(loader)
    loading[path] = nil
    if not ok then error(value, 2) end
    assert(value ~= nil, "module must return a value: " .. path)
    loaded[path] = value
    return value
end

local function domain(name, base)
    local result = table.clone(base or {})
    result.get = function(id) return native.read(name, id or 0) end
    result.patch = function(id, fields)
        if fields == nil then fields, id = id, 0 end
        native.patch(name, id, fields)
    end
    return result
end

local aliases = {abilities = "spells", armors = "armor", level_growth = "growth"}
local function canonical(name)
    name = string.gsub(name, "^data%.", "")
    return aliases[name] or name
end
data = table.clone(data)
local rawHas = data.has
data.has = function(name)
    if rawHas(name) then return true end
    return native.read ~= nil and pcall(function() native.read(canonical(name),0) end)
end
data.get = function(name, id) return native.read(canonical(name), id) end
data.patch = function(name, id, fields) native.patch(canonical(name), id, fields) end

local function bits(name)
    local function locate(bit)
        assert(bit >= 0 and bit % 1 == 0, "expected a nonnegative bit index")
        return math.floor(bit / 8), bit32.lshift(1, bit % 8)
    end
    return {
        get = function(bit)
            local index, mask = locate(bit)
            return bit32.btest(native.read(name, index).bits, mask)
        end,
        set = function(bit, enabled)
            local index, mask = locate(bit)
            local old = native.read(name, index).bits
            native.patch(name, index, {bits = if enabled then bit32.bor(old, mask) else bit32.band(old, bit32.bnot(mask))})
        end,
    }
end

game = table.clone(game)
party = domain("party", party)
party.lineup = function(order)
    local row = native.read("lineup", order or 0)
    local ids = {}
    for _, id in {row.first, row.second, row.third} do
        if id ~= 255 then table.insert(ids, id) end
    end
    return ids
end
party.set_lineup = function(ids)
    assert(#ids >= 1 and #ids <= 3, "expected one to three character IDs")
    native.command("lineup", ids[1], ids[2] or 255, ids[3] or 255)
end
party.swap = function(a,b)
    local ids = party.lineup()
    assert(ids[a] and ids[b], "invalid party position")
    ids[a], ids[b] = ids[b], ids[a]
    party.set_lineup(ids)
end
party.add = function(id)
    local ids = party.lineup()
    table.insert(ids,id)
    party.set_lineup(ids)
end
party.remove = function(id)
    local ids = party.lineup()
    table.remove(ids,assert(table.find(ids,id), "character is not active"))
    party.set_lineup(ids)
end
party.recalculate = function(id) native.command("recalculate", id) end
party.heal = function() party.restore(100,100) end
party.zenny = function() return native.read("wallet", 0).zenny end
party.set_zenny = function(value) native.patch("wallet", 0, {zenny=value}) end
party.skills = domain("skills")
game.party = party
inventory = table.clone(inventory)
inventory.count = function(category, item) return native.inventory(category, item) end
inventory.set = function(category, item, count) native.inventory(category, item, count) end
inventory.add = function(category, item, count)
    inventory.set(category, item, inventory.count(category, item) + (count or 1))
end
inventory.remove = function(category, item, count)
    inventory.set(category, item, math.max(0,inventory.count(category, item) - (count or 1)))
end
inventory.notes = domain("notes")
game.inventory = inventory

local battle = domain("slots")
battle.state = function()
    local state = native.read("battle",0)
    state.active = state.mode == 5
    return state
end
battle.damage = function(slot, amount)
    local row = battle.get(slot)
    battle.patch(slot,{hp=math.clamp(row.hp-amount,0,row.max_hp)})
end
battle.heal = function(slot, amount) battle.damage(slot,-amount) end
battle.status = function(slot, mask, enabled)
    local old = battle.get(slot).status
    battle.patch(slot,{status=if enabled then bit32.bor(old,mask) else bit32.band(old,bit32.bnot(mask))})
end
battle.start = function(id) native.command("encounter",id) end
battle.order = function(turn) return native.read("order", turn).slot end
battle.swap_turns = function(a,b) native.command("swap_turns",a,b) end
game.battle = battle
game.field = domain("field")
game.field.actors = domain("actors")
game.field.warp = function(area,x,y,facing) native.command("warp",area,x,y,facing or 0) end
game.world = game.field
game.flags = bits("flags")
game.flags.story = bits("story")
game.flags.chests = bits("chests")
game.shops = domain("shops")
game.fishing = domain("fishing")
game.fairy = domain("fairy")
game.masters = domain("masters")
game.masters.flags = domain("master_flags")
game.genes = domain("genes")
game.genes.unlocked = function(id)
    assert(id>=0 and id<18 and id%1==0,"invalid gene")
    return bit32.btest(native.read("dragon",0).bits,bit32.lshift(1,id))
end
game.genes.unlock = function(id, enabled)
    local current = game.genes.unlocked(id)
    if current ~= (enabled ~= false) then
        native.patch("dragon",0,{bits=bit32.bxor(native.read("dragon",0).bits,bit32.lshift(1,id))})
    end
end
game.time = domain("time")
local tick, held, pressed, released = 0, 0, 0, 0
local timers, nextId = {}, 0
local function schedule(delay, callback, repeating)
    assert(delay >= 1 and delay <= 2147483647 and delay%1==0 and type(callback)=="function","invalid timer")
    assert(#timers < 128,"timer limit reached")
    nextId += 1
    table.insert(timers, {id=nextId, due=tick+delay, period=if repeating then delay else 0, run=callback})
    return nextId
end
local function cancel(id)
    for _, timer in timers do
        if timer.id==id then timer.cancelled=true end
    end
end
game.time.frame = function() return tick end
game.timers = {
    after=function(delay, callback) return schedule(delay,callback,false) end,
    every=function(delay, callback) return schedule(delay,callback,true) end,
    cancel=cancel,
}
after, every = game.timers.after, game.timers.every
local eventAliases = {
    ["battle.turn"] = "battle.turn_start",
    ["area.enter"] = "field.area_enter",
    ["menu.open"] = "menu.opened",
    learn = "party.skill_learned",
    ["dragon.shift"] = "battle.form_change",
    ["fishing.catch"] = "minigame.fishing_catch",
    ["fishing.trade"] = "minigame.fishing_trade",
    ["fairy.tick"] = "minigame.fairy_tick",
    ["input.state"] = "input",
}
local filterAliases = {
    ["dragon.form"] = "battle.dragon_form",
    ["dragon.ap_cost"] = "battle.dragon_ap_cost",
    ["dragon.gene_equipped"] = "battle.gene_equipped",
    ["master.levels"] = "party.master_levels",
    ["master.teach_again"] = "party.master_teach_again",
    ["fishing.tension"] = "minigame.fishing_tension",
    ["fishing.lure_keep"] = "minigame.fishing_lure_keep",
    ["fairy.room_news"] = "minigame.fairy_room_news",
}
local function on(name, callback)
    mods.on(eventAliases[name] or name, callback)
end
local function filter(name, callback)
    mods.filter(filterAliases[name] or name, callback)
end
game.events = {on=on, filter=filter, func=mods.func}
mod = table.clone(mods)
mod.on = on
mod.filter = filter
if native.text then
    text = {
        get=function(key,fallback)
            local value=native.text(key)
            return if value=="" then fallback else value
        end,
        patch=function(key,value) native.text(key,value) end,
    }
end
local domains = {["text"]=native.text, ["game.party"]=native.read, ["game.battle"]=native.read, ["game.inventory"]=native.inventory,
    ["game.field"]=native.read, ["data.patch"]=native.patch, ["ui.menu"]=native.register,
    ["mod.settings"]=native.setting, ["mem"]=native.memory, ["ui.hud"]=native.draw,
    ["input.rumble"]=hostInput and hostInput.rumble, ["audio.play_se"]=hostAudio and hostAudio.play_se,
    ["ui.toast"]=hostUi and hostUi.toast, ["mod.emit"]=mods.emit, ["mod.on_custom"]=mods.on_custom}
mod.api = table.freeze({
    revision=mods.api.revision,
    has=function(name) return domains[name] ~= nil or mods.api.has(eventAliases[name] or filterAliases[name] or name) end,
})
data.apply = function(rows)
    for _, row in ipairs(rows) do data.patch(row.table, row.id, row.fields) end
end
mod.warn = function(message) mods.log("WARN " .. tostring(message), "warn") end
mod.error = function(message) mods.log("ERROR " .. tostring(message), "error") end
mod.after, mod.every = after, every
input = {
    held=function(mask) return if mask then bit32.btest(held,mask) else held end,
    pressed=function(mask) return if mask then bit32.btest(pressed,mask) else pressed end,
    released=function(mask) return if mask then bit32.btest(released,mask) else released end,
    rumble=function(low,high,ms)
        if hostInput and hostInput.rumble then hostInput.rumble(low,high,ms) end
    end,
    bind=function(mask,callback)
        on("input",function(_,down) if bit32.btest(down,mask) then callback() end end)
    end,
}
if mods.api.has("frame") then
    mods.on("frame",function(_,buttons,down,up)
        tick, held, pressed, released = tick + 1, buttons, down, up
        for i = 1,#timers do
            local timer = timers[i]
            if not timer.cancelled and timer.due <= tick then
                timer.cancelled = timer.period == 0
                timer.due = tick + timer.period
                timer.run(tick)
            end
        end
        for i = #timers,1,-1 do
            if timers[i].cancelled then table.remove(timers,i) end
        end
    end)
end
ui = {
    text=function(x,y,text,color,size) native.draw(x,y,0,size or 20,color or 0xffffff,tostring(text)) end,
    rect=function(x,y,w,h,color) native.draw(x,y,w,h,color,"") end,
    toast=function(message,style)
        if hostUi and hostUi.toast then hostUi.toast(message,style) else game.message(message) end
    end,
}
ui.panel=ui.rect
ui.bar=function(x,y,w,h,fraction,color)
    ui.rect(x,y,w,h,0x202530)
    ui.rect(x,y,math.floor(w*math.clamp(fraction,0,1)),h,color)
end
audio = {
    cue=game.cue,
    sfx=function(id) native.command("sfx",id) end,
    play_se=function(id)
        if hostAudio and hostAudio.play_se then hostAudio.play_se(id) else native.command("sfx",id) end
    end,
    bgm=function() return game.field.get().bgm end,
}
if native.memory then
    mem = {sym=native.symbol, read_bytes=native.memory, write_bytes=function(addr,bytes) native.memory(addr,#bytes,bytes) end}
    for _, name in {"u8","u16","u32","i16","i32"} do
        local width = tonumber(string.sub(name,2))/8
        local read, write = buffer["read"..name], buffer["write"..name]
        mem["read_"..name] = function(addr) return read(buffer.fromstring(native.memory(addr,width)),0) end
        mem["write_"..name] = function(addr,value)
            local signed = string.sub(name,1,1)=="i"
            local limit = 2^(width*8-(if signed then 1 else 0))
            assert(value%1==0 and value<limit and value>=(if signed then -limit else 0),"integer out of bounds")
            local bytes = buffer.create(width)
            write(bytes,0,value)
            mem.write_bytes(addr,buffer.tostring(bytes))
        end
    end
end


ui.hud = function(callback) on("frame", callback) end
if native.setting then
    local callbacks, actions = {}, {}
    local function get(key) return (native.setting(key)) end
    local function set(key, value) return (native.setting(key, value)) end
    local function watch(key, callback)
        local _, index = native.setting(key)
        assert(type(callback) == "function", "expected a function")
        callbacks[index] = {key, callback}
    end
    mod.settings = table.freeze({get=get, set=set, on_change=watch})
    local function action(key, callback)
        local _, index, button = native.setting(key)
        assert(button and type(callback) == "function", "expected an action and callback")
        actions[index] = callback
    end
    on("settings.change", function(index)
        local listener = callbacks[index]
        if listener then listener[2](get(listener[1]),listener[1]) end
    end)
    on("menu.action", function(index)
        if actions[index] then actions[index]() end
    end)

    local function identifier(key)
        assert(type(key)=="string" and string.match(key, "^[a-z0-9_]+$"), "invalid menu field")
        return key
    end
    local function scalar(value)
        if type(value) == "string" then
            return '"' .. string.gsub(value,'[\\"]',function(c) return "\\"..c end) .. '"'
        end
        assert(type(value)=="boolean" or type(value)=="number", "expected a scalar")
        return tostring(value)
    end
    local function encode(key, value)
        if type(value) ~= "table" then return scalar(value) end
        if key=="enabled_when" or key=="visible_when" then
            local field,test = next(value)
            assert(field and next(value,field)==nil,"expected one condition")
            return "{"..identifier(field).."="..scalar(test).."}"
        end
        local options = {}
        for _,option in ipairs(value) do table.insert(options,scalar(option)) end
        return "["..table.concat(options,",").."]"
    end
    local function register(row, callback)
        local fields = {}
        for key,value in row do
            table.insert(fields,identifier(key).."="..encode(key,value))
        end
        native.register(table.concat(fields,"\n"))
        if callback then
            local _,_,button = native.setting(row.key)
            if button then action(row.key,callback) else watch(row.key,callback) end
        end
    end
    ui.menu = {register=register, action=action}
    for _,kind in {"page","toggle","slider","choice","button","section"} do
        ui.menu[kind] = function(row, callback)
            local copy=table.clone(row)
            copy.type=kind
            register(copy, callback)
        end
    end
end
