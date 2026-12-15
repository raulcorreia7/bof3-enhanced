--!strict
-- Typed wrappers for BOF3 domain hooks and cross-mod custom events.

export type EventsModule = {
    on: (name: string, callback: EventCallback) -> (),
    filter: (name: string, callback: Hook) -> (),
    emit: (event: string, payload: CustomPayload?) -> (),
    on_custom: (event: string, callback: CustomEventCallback) -> (),
    has: (name: string) -> boolean,
}

local function on(name: string, callback: EventCallback): ()
    mod.on(name, callback)
end

local function filter(name: string, callback: Hook): ()
    mod.filter(name, callback)
end

local function emit(event: string, payload: CustomPayload?): ()
    mod.emit(event, payload)
end

local function on_custom(event: string, callback: CustomEventCallback): ()
    mod.on_custom(event, callback)
end

local function has(name: string): boolean
    return mod.api.has(name)
end

local Events: EventsModule = {
    on = on,
    filter = filter,
    emit = emit,
    on_custom = on_custom,
    has = has,
}

return table.freeze(Events)
