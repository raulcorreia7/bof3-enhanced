--!strict
-- 24-bit RGB color packing, interpolation, and named palette helpers for `ui.*`.

export type ColorModule = {
    WHITE: number,
    BLACK: number,
    GOLD: number,
    CRIMSON: number,
    EMERALD: number,
    AZURE: number,
    PANEL_BG: number,
    PANEL_BORDER: number,
    rgb: (r: number, g: number, b: number) -> number,
    from_hex: (hex: string) -> number,
    unpack: (color: number) -> (number, number, number),
    lerp: (a: number, b: number, t: number) -> number,
    darken: (color: number, factor: number) -> number,
    lighten: (color: number, factor: number) -> number,
}

local function clamp_byte(value: number): number
    return math.clamp(math.floor(value + 0.5), 0, 255)
end

local function rgb(r: number, g: number, b: number): number
    return bit32.bor(bit32.lshift(clamp_byte(r), 16), bit32.lshift(clamp_byte(g), 8), clamp_byte(b))
end

local function unpack_rgb(color: number): (number, number, number)
    local r: number = bit32.band(bit32.rshift(color, 16), 0xFF)
    local g: number = bit32.band(bit32.rshift(color, 8), 0xFF)
    local b: number = bit32.band(color, 0xFF)
    return r, g, b
end

local function from_hex(hex: string): number
    local cleaned: string = string.gsub(hex, "^#", "")
    assert(#cleaned == 6, "expected a 6-digit hex color")
    local parsed: number? = tonumber(cleaned, 16)
    assert(parsed ~= nil, "invalid hex color: " .. hex)
    return parsed
end

local function lerp(a: number, b: number, t: number): number
    local u: number = math.clamp(t, 0, 1)
    local ar: number, ag: number, ab: number = unpack_rgb(a)
    local br: number, bg: number, bb: number = unpack_rgb(b)
    return rgb(ar + (br - ar) * u, ag + (bg - ag) * u, ab + (bb - ab) * u)
end

local function darken(color: number, factor: number): number
    return lerp(color, 0x000000, factor)
end

local function lighten(color: number, factor: number): number
    return lerp(color, 0xFFFFFF, factor)
end

local Color: ColorModule = {
    WHITE = 0xFFFFFF,
    BLACK = 0x000000,
    GOLD = 0xE5C07B,
    CRIMSON = 0xE06C75,
    EMERALD = 0x98C379,
    AZURE = 0x61AFEF,
    PANEL_BG = 0x121826,
    PANEL_BORDER = 0x5A7AB8,
    rgb = rgb,
    from_hex = from_hex,
    unpack = unpack_rgb,
    lerp = lerp,
    darken = darken,
    lighten = lighten,
}

return table.freeze(Color)
