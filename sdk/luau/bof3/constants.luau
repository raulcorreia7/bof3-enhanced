--!strict
-- Named game constants for characters, pad masks, statuses, elements, categories, and Dev Room.

export type CharacterIds = {
    RYU: number,
    NINA: number,
    REI: number,
    TEEPO: number,
    GARR: number,
    PECO: number,
    MOMO: number,
}

export type PadBits = {
    L2: number,
    R2: number,
    L1: number,
    R1: number,
    TRIANGLE: number,
    CIRCLE: number,
    CROSS: number,
    SQUARE: number,
    SELECT: number,
    L3: number,
    R3: number,
    START: number,
    UP: number,
    RIGHT: number,
    DOWN: number,
    LEFT: number,
}

export type StatusBits = {
    POISON: number,
    BLIND: number,
    CONFUSE: number,
    SLEEP: number,
    SILENCE: number,
    PARALYZE: number,
    BERSERK: number,
    KO: number,
}

export type ItemCategories = {
    ITEM: number,
    WEAPON: number,
    ARMOR: number,
    ACCESSORY: number,
    VITAL: number,
}

export type DevRoomTabs = {
    AREAS: number,
    BATTLES: number,
    BOSSES: number,
    ENEMIES: number,
    ITEMS: number,
    SHOPS: number,
    ABILITIES: number,
    MASTERS: number,
    PARTY: number,
    BATTLE: number,
    ACTORS: number,
    SPRITES: number,
    FLAGS: number,
    ASSETS: number,
    DIAGNOSTICS: number,
    EXTENSIONS: number,
}

export type DevRoomHalls = {
    CONTROL: number,
    WORLD: number,
    BESTIARY: number,
    INVENTORY: number,
    TRAINING: number,
}

export type ConstantsModule = {
    CHARACTER: CharacterIds,
    PAD: PadBits,
    STATUS: StatusBits,
    ITEM_CATEGORY: ItemCategories,
    DEV_ROOM_TAB: DevRoomTabs,
    DEV_ROOM_HALL: DevRoomHalls,
    ELEMENTS: StringList,
}

local CHARACTER: CharacterIds = {
    RYU = 0,
    NINA = 1,
    REI = 2,
    TEEPO = 3,
    GARR = 4,
    PECO = 5,
    MOMO = 6,
}

local PAD: PadBits = {
    L2 = 0x0001,
    R2 = 0x0002,
    L1 = 0x0004,
    R1 = 0x0008,
    TRIANGLE = 0x0010,
    CIRCLE = 0x0020,
    CROSS = 0x0040,
    SQUARE = 0x0080,
    SELECT = 0x0100,
    L3 = 0x0200,
    R3 = 0x0400,
    START = 0x0800,
    UP = 0x1000,
    RIGHT = 0x2000,
    DOWN = 0x4000,
    LEFT = 0x8000,
}

local STATUS: StatusBits = {
    POISON = 0x0001,
    BLIND = 0x0002,
    CONFUSE = 0x0004,
    SLEEP = 0x0008,
    SILENCE = 0x0010,
    PARALYZE = 0x0020,
    BERSERK = 0x0040,
    KO = 0x8000,
}

local ITEM_CATEGORY: ItemCategories = {
    ITEM = 0,
    WEAPON = 1,
    ARMOR = 2,
    ACCESSORY = 3,
    VITAL = 4,
}

local DEV_ROOM_TAB: DevRoomTabs = {
    AREAS = 0,
    BATTLES = 1,
    BOSSES = 2,
    ENEMIES = 3,
    ITEMS = 4,
    SHOPS = 5,
    ABILITIES = 6,
    MASTERS = 7,
    PARTY = 8,
    BATTLE = 9,
    ACTORS = 10,
    SPRITES = 11,
    FLAGS = 12,
    ASSETS = 13,
    DIAGNOSTICS = 14,
    EXTENSIONS = 15,
}

local DEV_ROOM_HALL: DevRoomHalls = {
    CONTROL = 0,
    WORLD = 1,
    BESTIARY = 2,
    INVENTORY = 3,
    TRAINING = 4,
}

local ELEMENTS: StringList = {
    "fire",
    "frost",
    "electric",
    "earth",
    "wind",
    "holy",
    "psionic",
    "ailment",
    "death",
}

local Constants: ConstantsModule = {
    CHARACTER = CHARACTER,
    PAD = PAD,
    STATUS = STATUS,
    ITEM_CATEGORY = ITEM_CATEGORY,
    DEV_ROOM_TAB = DEV_ROOM_TAB,
    DEV_ROOM_HALL = DEV_ROOM_HALL,
    ELEMENTS = ELEMENTS,
}

table.freeze(CHARACTER)
table.freeze(PAD)
table.freeze(STATUS)
table.freeze(ITEM_CATEGORY)
table.freeze(DEV_ROOM_TAB)
table.freeze(DEV_ROOM_HALL)
table.freeze(ELEMENTS)

return table.freeze(Constants)
