--!strict
-- Binary buffer and hex encoding helpers for `data.override`, `mem`, and `mod.read_asset`.

export type CodecModule = {
    read_u8: (bytes: string, offset: number) -> number,
    read_u16: (bytes: string, offset: number) -> number,
    read_u32: (bytes: string, offset: number) -> number,
    read_i16: (bytes: string, offset: number) -> number,
    read_i32: (bytes: string, offset: number) -> number,
    write_u8: (value: number) -> string,
    write_u16: (value: number) -> string,
    write_u32: (value: number) -> string,
    write_i16: (value: number) -> string,
    write_i32: (value: number) -> string,
    hex_encode: (bytes: string) -> string,
    hex_decode: (hex: string) -> string,
    patch_bytes: (bytes: string, offset: number, replacement: string) -> string,
}

local function read_u8(bytes: string, offset: number): number
    return buffer.readu8(buffer.fromstring(bytes), offset)
end

local function read_u16(bytes: string, offset: number): number
    return buffer.readu16(buffer.fromstring(bytes), offset)
end

local function read_u32(bytes: string, offset: number): number
    return buffer.readu32(buffer.fromstring(bytes), offset)
end

local function read_i16(bytes: string, offset: number): number
    return buffer.readi16(buffer.fromstring(bytes), offset)
end

local function read_i32(bytes: string, offset: number): number
    return buffer.readi32(buffer.fromstring(bytes), offset)
end

local function write_u8(value: number): string
    local buf: buffer = buffer.create(1)
    buffer.writeu8(buf, 0, value)
    return buffer.tostring(buf)
end

local function write_u16(value: number): string
    local buf: buffer = buffer.create(2)
    buffer.writeu16(buf, 0, value)
    return buffer.tostring(buf)
end

local function write_u32(value: number): string
    local buf: buffer = buffer.create(4)
    buffer.writeu32(buf, 0, value)
    return buffer.tostring(buf)
end

local function write_i16(value: number): string
    local buf: buffer = buffer.create(2)
    buffer.writei16(buf, 0, value)
    return buffer.tostring(buf)
end

local function write_i32(value: number): string
    local buf: buffer = buffer.create(4)
    buffer.writei32(buf, 0, value)
    return buffer.tostring(buf)
end

local function hex_encode(bytes: string): string
    local parts: StringList = {}
    for i = 1, #bytes do
        table.insert(parts, string.format("%02x", string.byte(bytes, i)))
    end
    return table.concat(parts)
end

local function hex_decode(hex: string): string
    local cleaned: string = string.gsub(hex, "%s+", "")
    assert(#cleaned % 2 == 0, "hex string must have even length")
    local count: number = math.floor(#cleaned / 2)
    local buf: buffer = buffer.create(count)
    for i = 0, count - 1 do
        local chunk: string = string.sub(cleaned, i * 2 + 1, i * 2 + 2)
        local byte_val: number? = tonumber(chunk, 16)
        assert(byte_val ~= nil, "invalid hex byte: " .. chunk)
        buffer.writeu8(buf, i, byte_val)
    end
    return buffer.tostring(buf)
end

local function patch_bytes(bytes: string, offset: number, replacement: string): string
    assert(offset >= 0 and offset + #replacement <= #bytes, "patch range out of bounds")
    local buf: buffer = buffer.fromstring(bytes)
    local src: buffer = buffer.fromstring(replacement)
    buffer.copy(buf, offset, src, 0, #replacement)
    return buffer.tostring(buf)
end

local Codec: CodecModule = {
    read_u8 = read_u8,
    read_u16 = read_u16,
    read_u32 = read_u32,
    read_i16 = read_i16,
    read_i32 = read_i32,
    write_u8 = write_u8,
    write_u16 = write_u16,
    write_u32 = write_u32,
    write_i16 = write_i16,
    write_i32 = write_i32,
    hex_encode = hex_encode,
    hex_decode = hex_decode,
    patch_bytes = patch_bytes,
}

return table.freeze(Codec)
