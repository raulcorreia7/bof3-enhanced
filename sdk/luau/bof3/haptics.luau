--!strict
-- Tactile rumble presets and scaled pulse helpers over `input.rumble`.

export type RumbleCue = {
    low: number,
    high: number,
    ms: number,
}

export type RumbleCueMap = { [string]: RumbleCue }

export type CueName =
    "light_hit"
    | "heavy_hit"
    | "crit"
    | "spell_cast"
    | "dragon_shift"
    | "boss_roar"
    | "fishing_bite"
    | "chest_open"
    | "heartbeat"

export type HapticsModule = {
    presets: RumbleCueMap,
    scale_cue: (cue: RumbleCue, scale: number) -> RumbleCue,
    pulse: (low: number, high: number, ms: number) -> (),
    play_cue: (cue: RumbleCue, scale: number?) -> (),
    play: (name: CueName, scale: number?) -> (),
}

local function make_cue(low: number, high: number, ms: number): RumbleCue
    local cue: RumbleCue = { low = low, high = high, ms = ms }
    return table.freeze(cue) :: RumbleCue
end

local raw_presets: RumbleCueMap = {
    light_hit = make_cue(0.25, 0.20, 65),
    heavy_hit = make_cue(0.65, 0.45, 115),
    crit = make_cue(0.90, 0.75, 160),
    spell_cast = make_cue(0.30, 0.55, 140),
    dragon_shift = make_cue(0.95, 0.80, 360),
    boss_roar = make_cue(1.00, 0.40, 420),
    fishing_bite = make_cue(0.15, 0.65, 85),
    chest_open = make_cue(0.20, 0.45, 110),
    heartbeat = make_cue(0.35, 0.10, 70),
}

local presets: RumbleCueMap = table.freeze(raw_presets) :: RumbleCueMap

local function scale_cue(cue: RumbleCue, scale: number): RumbleCue
    local factor: number = math.clamp(scale, 0, 1)
    return {
        low = math.clamp(cue.low * factor, 0, 1),
        high = math.clamp(cue.high * factor, 0, 1),
        ms = math.clamp(math.floor(cue.ms), 0, 5000),
    }
end

local function pulse(low: number, high: number, ms: number): ()
    local duration: number = math.clamp(math.floor(ms), 0, 5000)
    if duration <= 0 then
        return
    end
    input.rumble(math.clamp(low, 0, 1), math.clamp(high, 0, 1), duration)
end

local function play_cue(cue: RumbleCue, scale: number?): ()
    local factor: number = if scale ~= nil then scale else 1
    if factor <= 0 then
        return
    end
    local scaled: RumbleCue = scale_cue(cue, factor)
    pulse(scaled.low, scaled.high, scaled.ms)
end

local function play(name: CueName, scale: number?): ()
    local cue: RumbleCue? = presets[name]
    if cue ~= nil then
        play_cue(cue, scale)
    end
end

local Haptics: HapticsModule = {
    presets = presets,
    scale_cue = scale_cue,
    pulse = pulse,
    play_cue = play_cue,
    play = play,
}

return table.freeze(Haptics)
