--!strict
-- Deterministic, domain-separated RNG helpers backed by xoshiro256++.

export type IntRange = {
    min: number,
    max: number,
}

export type WeightedEntry = {
    id: number,
    weight: number,
}

export type WeightedList = { WeightedEntry }

export type RngModule = {
    stream: (domain: string) -> RngStream,
    roll: (stream: RngStream, range: IntRange) -> number,
    chance: (stream: RngStream, probability: number) -> boolean,
    percent_chance: (stream: RngStream, percent: number) -> boolean,
    pick_index: (stream: RngStream, count: number) -> number?,
    pick_weighted: (stream: RngStream, entries: WeightedList) -> number?,
}

local function stream(domain: string): RngStream
    return mods.rng(domain)
end

local function roll(source: RngStream, range: IntRange): number
    if range.min >= range.max then
        return range.min
    end
    return source:int(range.min, range.max)
end

local function chance(source: RngStream, probability: number): boolean
    return source:chance(probability)
end

local function percent_chance(source: RngStream, percent: number): boolean
    return source:chance(percent / 100)
end

local function pick_index(source: RngStream, count: number): number?
    local total: number = math.floor(count)
    if total <= 0 then
        return nil
    end
    return source:int(1, total)
end

local function pick_weighted(source: RngStream, entries: WeightedList): number?
    local total: number = 0
    for _: number, entry: WeightedEntry in ipairs(entries) do
        if entry.weight > 0 then
            total += entry.weight
        end
    end
    if total <= 0 then
        return nil
    end
    local target: number = source:float() * total
    local cursor: number = 0
    for _: number, entry: WeightedEntry in ipairs(entries) do
        if entry.weight > 0 then
            cursor += entry.weight
            if target < cursor then
                return entry.id
            end
        end
    end
    return entries[#entries].id
end

local Rng: RngModule = {
    stream = stream,
    roll = roll,
    chance = chance,
    percent_chance = percent_chance,
    pick_index = pick_index,
    pick_weighted = pick_weighted,
}

return table.freeze(Rng)
