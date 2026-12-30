local native = _bindings
_bindings = nil
local hostInput, hostAudio, hostUI = input, audio, ui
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
local rawExtend = data.extend
local function readBaseRow(domainName, id)
    if not native.read or type(id) ~= "number" or id % 1 ~= 0 then return nil end
    local ok, row = pcall(native.read, canonical(domainName), id)
    if not ok or type(row) ~= "table" then return nil end
    return row
end
data.has = function(name)
    if rawHas(name) then return true end
    return native.read ~= nil and pcall(function() native.read(canonical(name), 0) end)
end
data.get = function(name, id)
    if native.proto_is_tombstoned and native.proto_is_tombstoned(name, id) then
        return nil
    end
    local staged = if native.proto_get then native.proto_get(name, id) else nil
    local base = readBaseRow(name, id)
    if base == nil then return staged end
    if staged == nil then return base end
    local merged = table.clone(base)
    for k, v in staged do merged[k] = v end
    return merged
end
data.patch = function(name, id, fields)
    if type(id) == "number" and native.patch and readBaseRow(name, id) ~= nil then
        native.patch(canonical(name), id, fields)
        if native.proto_patch then
            pcall(native.proto_patch, name, id, fields, true)
        end
        return true
    end
    assert(native.proto_patch, "data.patch prototype staging is unavailable")
    return native.proto_patch(name, id, fields)
end
data.remove = function(name, id)
    assert(native.proto_remove, "data.remove prototype staging is unavailable")
    return native.proto_remove(name, id)
end
data.restore = function(name, id)
    assert(native.proto_restore, "data.restore prototype staging is unavailable")
    return native.proto_restore(name, id)
end
data.ids = function(name)
    return if native.proto_ids then native.proto_ids(name) else {}
end
data.categories = function()
    return if native.proto_categories then native.proto_categories() else {}
end
data.count = function(name)
    if name == nil then
        return if native.proto_count then native.proto_count() else 0
    end
    local protoCount = if native.proto_count then native.proto_count(name) else 0
    if protoCount > 0 then return protoCount end
    if not native.table_info then return 0 end
    local count = native.table_info(canonical(name))
    return count or 0
end
data.generation = function()
    return if native.proto_generation then native.proto_generation() else 0
end
data.on_change = function(fn)
    assert(native.proto_on_change, "data.on_change is unavailable")
    return native.proto_on_change(fn)
end
data.row_size = function(name)
    if not native.table_info then return 0 end
    local _, row_size = native.table_info(canonical(name))
    return row_size or 0
end
data.tables = function()
    local info = mods.hooks and mods.hooks() or nil
    return if info and info.tables then info.tables else {}
end
data.stage = if native.data_stage then native.data_stage() else "control"
local rawDomains = {}
local function makeRawDomain(domainName)
    local cached = rawDomains[domainName]
    if cached then return cached end
    local proxy = setmetatable({}, {
        __index = function(_, id)
            if native.proto_is_tombstoned and native.proto_is_tombstoned(domainName, id) then
                return nil
            end
            local base = readBaseRow(domainName, id)
            local staged = if native.proto_get then native.proto_get(domainName, id) else nil
            if base == nil then return staged end
            if staged == nil then return base end
            local merged = table.clone(base)
            for k, v in staged do merged[k] = v end
            return merged
        end,
        __newindex = function(_, id, fields)
            assert(native.proto_set, "data.raw prototype staging is unavailable")
            if fields == nil then
                native.proto_set(domainName, id, nil)
                return
            end
            assert(type(fields) == "table", "data.raw entry must be a table or nil")
            native.proto_set(domainName, id, fields)
        end,
    })
    rawDomains[domainName] = proxy
    return proxy
end
data.raw = setmetatable({}, {
    __index = function(_, domainName)
        if type(domainName) ~= "string" or domainName == "" then return nil end
        return makeRawDomain(domainName)
    end,
    __newindex = function()
        error("assign fields inside data.raw.<domain>[id] rather than replacing a domain table", 2)
    end,
})
data.extend = function(first, maybeList)
    local list = if first == data and maybeList ~= nil then maybeList else first
    return rawExtend(list)
end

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
party.learn_ability = function(id, ability) native.command("learn_ability", id, ability) end
party.equip_ability = function(id, ability) native.command("equip_ability", id, ability) end
party.clear_abilities = function(id) native.command("clear_abilities", id) end
party.set_level = function(id, level) native.command("set_level", id, level) end
party.set_master = function(id, master) native.command("set_master", id, master) end
party.learn_master_skills = function(id, master) native.command("learn_master_skills", id, master) end
party.join = function(id) native.command("join_char", id) end
party.leave = function(id) native.command("remove_char", id) end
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
battle.start_formation = function(area,formation) native.command("encounter_formation",area,formation) end
battle.end_battle = function(result) native.command("battle_end",result or 1) end
battle.refill_ap = function() native.command("refill_ap") end
battle.order = function(turn) return native.read("order", turn).slot end
battle.swap_turns = function(a,b) native.command("swap_turns",a,b) end
game.battle = battle
game.field = domain("field")
game.field.actors = domain("actors")
game.field.spawn_actor = function(raw_id, x, y, z, vx, selection)
    native.command("actor_spawn", raw_id, x or 0, y or 0, z or 0)
end
game.field.hide_actor = function(slot, hidden) native.command("actor_hide", slot, if hidden then 1 else 0) end
game.field.interact_actor = function(slot) native.command("actor_interact", slot) end
game.field.warp_to_actor = function(slot) native.command("actor_warp_to", slot) end
game.field.bring_actor = function(slot) native.command("actor_bring", slot) end
game.field.warp = function(area,x,y,facing) native.command("warp",area,x,y,facing or 0) end
game.camera = domain("camera")
game.scenario = domain("scenario")
game.world = game.field
game.flags = bits("flags")
game.flags.story = bits("story")
game.flags.chests = bits("chests")
game.flags.search_spots = bits("search_spots")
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
    return mods.on(eventAliases[name] or name, callback)
end
local function filter(name, callback)
    return mods.filter(filterAliases[name] or name, callback)
end
game.events = {on=on, off=mods.off, filter=filter, func=mods.func}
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
    ["game.field"]=native.read, ["game.camera"]=native.read, ["game.scenario"]=native.read,
    ["data.patch"]=native.patch, ["data.count"]=native.table_info, ["ui.menu"]=native.register,
    ["mod.settings"]=native.setting, ["mem"]=native.memory, ["mem.symbols"]=native.symbols,
    ["ui.hud"]=native.draw, ["ui.canvas"]=native.draw_ex, ["ui.dev_room"]=native.dev_add_record,
    ["input.rumble"]=hostInput and hostInput.rumble, ["input.suppress"]=hostInput and hostInput.suppress,
    ["input.inject"]=hostInput and hostInput.inject, ["audio.play_se"]=hostAudio and hostAudio.play_se,
    ["audio.play_bgm"]=native.command, ["ui.toast"]=hostUI and hostUI.toast,
    ["ui.toast_keyed"]=hostUI and hostUI.toast_upsert,
    ["ui.overlay_layers"]=hostUI and hostUI.layer_set,
    ["mod.emit"]=mods.emit, ["mod.on_custom"]=mods.on_custom, ["mod.export"]=mods.export,
    ["mod.call"]=mods.call, ["mod.has_export"]=mods.has_export, ["mod.list_exports"]=mods.list_exports,
    ["mod.read_asset"]=mods.read_asset, ["mod.list_assets"]=mods.list_assets, ["mod.off"]=mods.off,
    ["host.settings"]=host and host.setting_get, ["console.register"]=console and console.register,
    ["render"]=render, ["render.lighting"]=render and render.set_spell_rule,
    ["render.atmosphere"]=render and render.override_atmosphere,
    ["render.lights"]=render and render.add_emitter,
    ["render.materials"]=render and render.set_material,
    ["events"]=events, ["events.on"]=events and events.on, ["events.off"]=events and events.off,
    ["haptics"]=haptics, ["haptics.play"]=haptics and haptics.play,
    ["lighting"]=lighting, ["lighting.pulse"]=lighting and lighting.pulse,
    ["weather"]=weather, ["weather.set"]=weather and weather.set,
    ["particles"]=particles, ["particles.emit"]=particles and particles.emit,
    ["rules"]=rules, ["remote"]=remote, ["commands"]=commands, ["script"]=script, ["util"]=util,
    ["util.sorted_pairs"]=util and util.sorted_pairs,
    ["mods.reload"]=mods.reload}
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
    suppress=function(mask)
        if hostInput and hostInput.suppress then hostInput.suppress(mask) end
    end,
    inject=function(mask)
        if hostInput and hostInput.inject then hostInput.inject(mask) end
    end,
    bind=function(mask,callback)
        return on("input",function(_,down) if bit32.btest(down,mask) then callback() end end)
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
    draw_ex=function(cmd)
        if native.draw_ex then native.draw_ex(cmd) end
    end,
    border=function(x,y,w,h,color,thickness,rounding,alpha)
        if native.draw_ex then
            native.draw_ex({kind="border",x=x,y=y,w=w,h=h,color=color,thickness=thickness or 1,rounding=rounding or 0,alpha=alpha or 255})
        end
    end,
    gradient=function(x,y,w,h,tl,tr,br,bl,alpha)
        if native.draw_ex then
            native.draw_ex({kind="gradient",x=x,y=y,w=w,h=h,color=tl,color2=tr,color3=br,color4=bl,alpha=alpha or 255})
        end
    end,
    line=function(x1,y1,x2,y2,color,thickness,alpha)
        if native.draw_ex then
            native.draw_ex({kind="line",x=x1,y=y1,x2=x2,y2=y2,color=color,thickness=thickness or 1,alpha=alpha or 255})
        end
    end,
    circle=function(x,y,radius,color,alpha)
        if native.draw_ex then
            native.draw_ex({kind="circle",x=x,y=y,w=radius,h=1,color=color,alpha=alpha or 255})
        end
    end,
    triangle=function(x1,y1,x2,y2,x3,y3,color,alpha)
        if native.draw_ex then
            native.draw_ex({kind="triangle",x=x1,y=y1,x2=x2,y2=y2,x3=x3,y3=y3,color=color,alpha=alpha or 255})
        end
    end,
    clip_push=function(x,y,w,h)
        if native.draw_ex then native.draw_ex({kind="clip_push",x=x,y=y,w=w,h=h,color=0}) end
    end,
    clip_pop=function()
        if native.draw_ex then native.draw_ex({kind="clip_pop",x=0,y=0,w=0,h=1,color=0}) end
    end,
    viewport=function()
        return if hostUI and hostUI.viewport then hostUI.viewport() else {width=1280,height=720,safe_x=0,safe_y=0,safe_w=1280,safe_h=720,dpi=1}
    end,
    measure_text=function(text,size,bold)
        if hostUI and hostUI.measure_text then return hostUI.measure_text(tostring(text),size or 20,bold or false) end
        return #tostring(text)*(size or 20)*0.55, size or 20
    end,
    dev_room={
        add_record=function(spec,cb) return native.dev_add_record ~= nil and native.dev_add_record(spec,cb) end,
        add_station=function(spec,cb) return native.dev_add_station ~= nil and native.dev_add_station(spec,cb) end,
    },
    toast=function(message,style,key,duration)
        if hostUI and hostUI.toast then hostUI.toast(message,style,key,duration) else game.message(message) end
    end,
    toast_upsert=function(key,message,style,duration)
        if hostUI and hostUI.toast_upsert then hostUI.toast_upsert(key,message,style,duration) else game.message(message) end
    end,
    toast_dismiss=function(key)
        if hostUI and hostUI.toast_dismiss then hostUI.toast_dismiss(key) end
    end,
    layer_set=function(id,commands,z_order)
        if hostUI and hostUI.layer_set then hostUI.layer_set(id,commands,z_order) end
    end,
    layer_clear=function(id)
        if hostUI and hostUI.layer_clear then hostUI.layer_clear(id) end
    end,
    layer={
        set=function(id,commands,z_order)
            if hostUI and hostUI.layer_set then hostUI.layer_set(id,commands,z_order) end
        end,
        clear=function(id)
            if hostUI and hostUI.layer_clear then hostUI.layer_clear(id) end
        end,
    },
}
if host then
    host = {
        info=host.info,
        settings={
            get=host.setting_get,
            set=host.setting_set,
            list=host.setting_list,
        },
    }
end
if render then
    local hostRender = render
    render = {
        lighting={
            set_spell_rule=hostRender.set_spell_rule,
            clear_spell_rule=hostRender.clear_spell_rule,
            clear_spell_rules=hostRender.clear_spell_rules,
            set_glow_colors=hostRender.set_glow_colors,
        },
        atmosphere={
            get=hostRender.get_atmosphere,
            override=hostRender.override_atmosphere,
            clear=hostRender.clear_atmosphere,
            set_area_profile=hostRender.set_area_profile,
            clear_area_profile=hostRender.clear_area_profile,
        },
        lights={
            add_emitter=hostRender.add_emitter,
            update_emitter=hostRender.update_emitter,
            remove_emitter=hostRender.remove_emitter,
            clear=hostRender.clear_emitters,
            add_vram_rule=hostRender.add_vram_rule,
            clear_vram_rules=hostRender.clear_vram_rules,
        },
        materials={
            set_profile=hostRender.set_material,
            clear_profile=hostRender.clear_material,
            clear_profiles=hostRender.clear_materials,
            reload=hostRender.reload_materials,
        },
    }
end
ui.panel=ui.rect
ui.bar=function(x,y,w,h,fraction,color)
    ui.rect(x,y,w,h,0x202530)
    ui.rect(x,y,math.floor(w*math.clamp(fraction,0,1)),h,color)
end
audio = {
    cue=game.cue,
    sfx=function(id) native.command("sfx",id) end,
    play_se=function(id)
        if hostAudio and hostAudio.play_se then hostAudio.play_se(id) else native.command("se",id) end
    end,
    bgm=function() return game.field.get().bgm end,
    play_bgm=function(track,level,shape) native.command("bgm",track,level or 100,shape or 8) end,
    stop_bgm=function() native.command("bgm_stop") end,
    set_muted=function(muted) native.command("bgm_mute",if muted then 1 else 0) end,
}
if native.memory then
    mem = {sym=native.symbol, symbols=native.symbols, read_bytes=native.memory, write_bytes=function(addr,bytes) native.memory(addr,#bytes,bytes) end}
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
