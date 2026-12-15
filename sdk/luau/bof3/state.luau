--!strict
-- Typed persistent storage helpers backed by `mods.storage`.

export type StorageScalar = boolean | number | string

export type StateModule = {
    get_bool: (key: string, fallback: boolean) -> boolean,
    set_bool: (key: string, value: boolean) -> (),
    get_number: (key: string, fallback: number) -> number,
    set_number: (key: string, value: number) -> (),
    get_string: (key: string, fallback: string) -> string,
    set_string: (key: string, value: string) -> (),
    increment: (key: string, delta: number?) -> number,
    decrement: (key: string, delta: number?, floor: number?) -> number,
    reset: (key: string, value: StorageScalar?) -> (),
}

local function get_bool(key: string, fallback: boolean): boolean
    local value: SettingValue? = mods.storage[key]
    if type(value) == "boolean" then
        return value
    end
    return fallback
end

local function set_bool(key: string, value: boolean): ()
    mods.storage[key] = value
end

local function get_number(key: string, fallback: number): number
    local value: SettingValue? = mods.storage[key]
    if type(value) == "number" then
        return value
    end
    return fallback
end

local function set_number(key: string, value: number): ()
    mods.storage[key] = value
end

local function get_string(key: string, fallback: string): string
    local value: SettingValue? = mods.storage[key]
    if type(value) == "string" then
        return value
    end
    return fallback
end

local function set_string(key: string, value: string): ()
    mods.storage[key] = value
end

local function increment(key: string, delta: number?): number
    local step: number = if delta ~= nil then delta else 1
    local next_value: number = get_number(key, 0) + step
    mods.storage[key] = next_value
    return next_value
end

local function decrement(key: string, delta: number?, floor: number?): number
    local step: number = if delta ~= nil then delta else 1
    local min_value: number = if floor ~= nil then floor else 0
    local next_value: number = math.max(min_value, get_number(key, 0) - step)
    mods.storage[key] = next_value
    return next_value
end

local function reset(key: string, value: StorageScalar?): ()
    if value ~= nil then
        mods.storage[key] = value
    else
        mods.storage[key] = 0
    end
end

local State: StateModule = {
    get_bool = get_bool,
    set_bool = set_bool,
    get_number = get_number,
    set_number = set_number,
    get_string = get_string,
    set_string = set_string,
    increment = increment,
    decrement = decrement,
    reset = reset,
}

return table.freeze(State)
