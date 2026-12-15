-- BOF3 Luau v1. Load as a definition file in a Luau language server.
type SettingValue = boolean | number | string
type Fields = {[string]: number}
type Record<T> = {get: (id: number) -> T, patch: (id: number, fields: Fields) -> ()}
type Singleton<T> = {get: () -> T, patch: (fields: Fields) -> ()}
type Stats = {
    id: number, hp: number, ap: number, max_hp: number, max_ap: number, level: number,
    exp: number, power: number, defense: number, agility: number, intelligence: number,
    willpower: number, critical: number, reprisal: number, evasion: number, accuracy: number,
    status: number, fire: number, frost: number, electric: number, earth: number, wind: number,
    holy: number, psionic: number, ailment: number, death: number,
}
type Character = Stats & {
    weapon: number, armor: number, shield: number, helmet: number, accessory1: number,
    accessory2: number, master: number, master_level: number, fatigue: number, party_flags: number,
    base_hp: number, base_ap: number, base_power: number, base_defense: number,
    base_agility: number, base_intelligence: number,
}
type Enemy = Stats & {
    ai: number, zenny: number, drop: number, steal: number, drop_rate: number, steal_rate: number,
}
type Party = Record<Character> & {
    skills: Record<{skill: number, attack: number, assist: number, healing: number}>,
    lineup: (order: number?) -> {number}, set_lineup: (ids: {number}) -> (),
    add: (id: number) -> (), remove: (id: number) -> (), swap: (a: number, b: number) -> (),
    level_locked: (id: number) -> boolean, set_level_locked: (id: number, locked: boolean) -> (),
    restore: (hpPercent: number, apPercent: number) -> (), heal: () -> (),
    recalculate: (id: number) -> (), zenny: () -> number, set_zenny: (value: number) -> (),
}
type Inventory = {
    count: (category: number, id: number) -> number,
    set: (category: number, id: number, count: number) -> (),
    grant: (category: number, id: number, count: number) -> (),
    add: (category: number, id: number, count: number?) -> (),
    remove: (category: number, id: number, count: number?) -> (),
    notes: Record<{ability: number}>,
}
type Battle = Record<Character | Enemy> & {
    state: () -> {active: boolean, mode: number, turn: number, formation: number, boss: number,
        acting: number, target: number, enemy_count: number, party_count: number,
        battle_count: number, turn_count: number, turn_cursor: number},
    start: (encounter: number) -> (), damage: (slot: number, amount: number) -> (),
    heal: (slot: number, amount: number) -> (), status: (slot: number, mask: number, enabled: boolean) -> (),
    order: (index: number) -> number, swap_turns: (a: number, b: number) -> (),
}
type Position = {x: number, y: number, z: number, facing: number, flags: number}
type Field = Singleton<Position & {
    area: number, previous: number, mode: number, request: number, scenario: number, step: number,
    controls: number, walk_flags: number, bgm: number, muted: number, steps: number, water: number,
}> & {
    actors: Record<Position>,
    warp: (area: number, x: number, y: number, facing: number?) -> (),
}
type Bits = {get: (index: number) -> boolean, set: (index: number, value: boolean) -> ()}
type Timer = (frames: number, callback: (tick: number) -> ()) -> number
type Hook = (...number) -> number
type Events = {
    on: (name: string, callback: (...number) -> boolean?) -> (),
    filter: (name: string, callback: Hook) -> (),
    func: (name: string, handlers: {
        pre: ((...number) -> (number | boolean)?)?,
        replace: ((original: Hook, ...number) -> number)?,
        post: ((result: number, ...number) -> number?)?,
    }) -> (),
}
type Core = Events & {
    api: {revision: number, has: (name: string) -> boolean},
    toggle: (key: string, enabled: boolean) -> (),
    log: (message: string) -> (), rng: (low: number?, high: number?) -> number,
    storage: {[string]: SettingValue},
}
type Change = (value: SettingValue, key: string) -> ()
type Settings = {
    get: (key: string) -> SettingValue,
    set: (key: string, value: SettingValue) -> SettingValue,
    on_change: (key: string, callback: Change) -> (),
}
type Widget = {
    type: string?, key: string, label: string, help: string?, parent: string?,
    default: SettingValue?, min: number?, max: number?, step: number?, unit: string?,
    options: {string}?, choices: {string}?, labels: {string}?,
    enabled_when: {[string]: SettingValue}?, visible_when: {[string]: SettingValue}?,
}
type Control = (widget: Widget, callback: Change?) -> ()
type Button = () -> ()
type Rect = (x: number, y: number, w: number, h: number, color: number) -> ()
type InputState = ((mask: number) -> boolean) & (() -> number)
type MemoryRead = (address: number) -> number
type MemoryWrite = (address: number, value: number) -> ()
type TableName = "items" | "weapons" | "armor" | "accessories" | "spells" | "shops" |
    "growth" | "vital_items" | "enemies" | "formations" | "encounters" | "masters" | "genes"

declare function require(path: string): any
declare mods: Core & {settings: {[string]: SettingValue}}
declare mod: Core & {
    settings: Settings, after: Timer, every: Timer,
    warn: (message: string) -> (), error: (message: string) -> (),
}
declare after: Timer
declare every: Timer
declare party: Party
declare inventory: Inventory
declare game: {
    party: Party, inventory: Inventory, battle: Battle, field: Field, world: Field,
    flags: Bits & {story: Bits, chests: Bits},
    time: Singleton<{hours: number, minutes: number, seconds: number, ticks: number}> & {frame: () -> number},
    timers: {after: Timer, every: Timer, cancel: (id: number) -> ()}, events: Events,
    shops: Record<Fields>, masters: Record<Fields> & {flags: Record<{met: number, apprenticed: number}>},
    genes: Record<{cost: number}> & {unlocked: (id: number) -> boolean, unlock: (id: number, enabled: boolean?) -> ()},
    fishing: Record<{record: number}>, fairy: Singleton<{count: number, culture: number, progress: number}>,
    message: (value: string) -> (), cue: (id: string) -> (), set_flag: (id: number, value: boolean) -> (),
    victory: () -> {fallen: number, wounded: number, turns: number, battle_count: number, enemy_count: number, party_count: number},
}
declare data: {
    get: (name: TableName, id: number) -> Fields,
    patch: (name: TableName, id: number, fields: Fields) -> (),
    apply: (rows: {{table: TableName, id: number, fields: Fields}}) -> (),
    has: (name: string) -> boolean, override: (name: string, id: number, bytes: string) -> (),
}
declare text: {get: (id: string, fallback: string?) -> string?, patch: (id: string, value: string) -> ()}
declare ui: {
    hud: (callback: (frame: number) -> ()) -> (),
    text: (x: number, y: number, value: string, color: number?, size: number?) -> (),
    rect: Rect, panel: Rect, bar: (x: number, y: number, w: number, h: number, fraction: number, color: number) -> (),
    toast: (message: string) -> (),
    menu: {
        register: (widget: Widget, callback: (Change | Button)?) -> (),
        button: (widget: Widget, callback: Button) -> (), action: (key: string, callback: Button) -> (),
        toggle: Control, slider: Control, choice: Control, page: (widget: Widget) -> (), section: (widget: Widget) -> (),
    },
}
declare input: {held: InputState, pressed: InputState, released: InputState, bind: (mask: number, callback: Button) -> ()}
declare audio: {sfx: (id: number) -> (), cue: (id: string) -> (), bgm: () -> number}
declare internals: {has: (path: string) -> boolean}?
declare mem: {
    sym: (symbol: string) -> number, read_bytes: (address: number, size: number) -> string,
    write_bytes: (address: number, data: string) -> (),
    read_u8: MemoryRead, read_u16: MemoryRead, read_u32: MemoryRead, read_i16: MemoryRead, read_i32: MemoryRead,
    write_u8: MemoryWrite, write_u16: MemoryWrite, write_u32: MemoryWrite, write_i16: MemoryWrite, write_i32: MemoryWrite,
}?
