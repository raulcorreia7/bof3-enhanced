--!strict
-- Typed readers for mod.toml setting values exposed via `mods.settings`.

export type RuleNumberBounds = {
    default: number,
    min: number,
    max: number,
}

export type RuleChoiceSpec = {
    default: string,
    allowed: StringList,
}

export type RulesModule = {
    raw: (key: string) -> SettingValue?,
    get_bool: (key: string, fallback: boolean) -> boolean,
    get_number: (key: string, fallback: number) -> number,
    get_int: (key: string, bounds: RuleNumberBounds) -> number,
    get_string: (key: string, fallback: string) -> string,
    get_choice: (key: string, spec: RuleChoiceSpec) -> string,
}

local function raw(key: string): SettingValue?
    return mods.settings[key]
end

local function get_bool(key: string, fallback: boolean): boolean
    local value: SettingValue? = mods.settings[key]
    if type(value) == "boolean" then
        return value
    end
    return fallback
end

local function get_number(key: string, fallback: number): number
    local value: SettingValue? = mods.settings[key]
    if type(value) == "number" then
        return value
    end
    return fallback
end

local function get_int(key: string, bounds: RuleNumberBounds): number
    local value: number = math.floor(get_number(key, bounds.default))
    if value < bounds.min then
        return bounds.min
    end
    if value > bounds.max then
        return bounds.max
    end
    return value
end

local function get_string(key: string, fallback: string): string
    local value: SettingValue? = mods.settings[key]
    if type(value) == "string" then
        return value
    end
    return fallback
end

local function get_choice(key: string, spec: RuleChoiceSpec): string
    local value: string = get_string(key, spec.default)
    for _: number, candidate: string in ipairs(spec.allowed) do
        if candidate == value then
            return value
        end
    end
    return spec.default
end

local Rules: RulesModule = {
    raw = raw,
    get_bool = get_bool,
    get_number = get_number,
    get_int = get_int,
    get_string = get_string,
    get_choice = get_choice,
}

return table.freeze(Rules)
