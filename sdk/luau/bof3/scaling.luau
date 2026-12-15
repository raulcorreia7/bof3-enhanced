--!strict
-- Pure integer and curve scaling helpers for BOF3 Enhanced mods.

export type ScaleBounds = {
    min: number,
    max: number,
}

export type StatCurve = {
    base: number,
    per_level: number,
    percent: number,
}

export type ScalingModule = {
    clamp: (value: number, min_value: number, max_value: number) -> number,
    clamp_bounds: (value: number, bounds: ScaleBounds) -> number,
    percent: (value: number, pct: number) -> number,
    ratio: (value: number, numerator: number, denominator: number) -> number,
    clamp_stat: (value: number, max_value: number) -> number,
    linear: (level: number, curve: StatCurve) -> number,
    step_bonus: (stacks: number, per_stack: number, max_stacks: number) -> number,
}

local function clamp(value: number, min_value: number, max_value: number): number
    if value < min_value then
        return min_value
    end
    if value > max_value then
        return max_value
    end
    return value
end

local function clamp_bounds(value: number, bounds: ScaleBounds): number
    return clamp(value, bounds.min, bounds.max)
end

local function percent(value: number, pct: number): number
    return math.floor((value * pct) / 100)
end

local function ratio(value: number, numerator: number, denominator: number): number
    if denominator == 0 then
        return value
    end
    return math.floor((value * numerator) / denominator)
end

local function clamp_stat(value: number, max_value: number): number
    return clamp(math.floor(value), 0, max_value)
end

local function linear(level: number, curve: StatCurve): number
    local steps: number = math.max(0, level - 1)
    local raw: number = curve.base + (steps * curve.per_level)
    return percent(raw, curve.percent)
end

local function step_bonus(stacks: number, per_stack: number, max_stacks: number): number
    local active: number = clamp(math.floor(stacks), 0, math.max(0, max_stacks))
    return active * per_stack
end

local Scaling: ScalingModule = {
    clamp = clamp,
    clamp_bounds = clamp_bounds,
    percent = percent,
    ratio = ratio,
    clamp_stat = clamp_stat,
    linear = linear,
    step_bonus = step_bonus,
}

return table.freeze(Scaling)
