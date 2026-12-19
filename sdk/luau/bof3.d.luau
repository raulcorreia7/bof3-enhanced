-- BOF3 Enhanced Luau v1 SDK type definitions.
-- Every API surface uses explicit named types (zero `any`, zero anonymous table types).

export type SettingValue = boolean | number | string
export type LogSeverity = "error" | "warn" | "info" | "debug" | "trace"
export type ToastStyle = "info" | "warn" | "warning" | "danger" | "error" | "success"
export type ElementKey =
    "fire"
    | "frost"
    | "electric"
    | "earth"
    | "wind"
    | "holy"
    | "psionic"
    | "ailment"
    | "death"
export type TableName =
    "items"
    | "weapons"
    | "armor"
    | "accessories"
    | "spells"
    | "shops"
    | "growth"
    | "vital_items"
    | "enemies"
    | "formations"
    | "encounters"
    | "masters"
    | "genes"

export type NumberList = { number }
export type StringList = { string }
export type Fields = { [string]: number }
export type SettingsMap = { [string]: SettingValue }
export type StorageMap = { [string]: SettingValue }
export type ConditionMap = { [string]: SettingValue }

export type CustomScalar = boolean | number | string
export type CustomPayloadTable = { [string]: CustomScalar }
export type CustomPayload = CustomScalar | CustomPayloadTable | nil

export type Record<T> = {
    get: (id: number) -> T,
    patch: (id: number, fields: Fields) -> (),
}

export type Singleton<T> = {
    get: () -> T,
    patch: (fields: Fields) -> (),
}

export type Stats = {
    id: number,
    hp: number,
    ap: number,
    max_hp: number,
    max_ap: number,
    level: number,
    exp: number,
    power: number,
    defense: number,
    agility: number,
    intelligence: number,
    willpower: number,
    critical: number,
    reprisal: number,
    evasion: number,
    accuracy: number,
    status: number,
    fire: number,
    frost: number,
    electric: number,
    earth: number,
    wind: number,
    holy: number,
    psionic: number,
    ailment: number,
    death: number,
}

export type CharacterExtra = {
    weapon: number,
    armor: number,
    shield: number,
    helmet: number,
    accessory1: number,
    accessory2: number,
    master: number,
    master_level: number,
    fatigue: number,
    party_flags: number,
    base_hp: number,
    base_ap: number,
    base_power: number,
    base_defense: number,
    base_agility: number,
    base_intelligence: number,
}

export type Character = Stats & CharacterExtra

export type EnemyExtra = {
    ai: number,
    zenny: number,
    drop: number,
    steal: number,
    drop_rate: number,
    steal_rate: number,
}

export type Enemy = Stats & EnemyExtra
export type Combatant = Character | Enemy

export type SkillEntry = {
    skill: number,
    attack: number,
    assist: number,
    healing: number,
}

export type NoteEntry = {
    ability: number,
}

export type PartyMethods = {
    skills: Record<SkillEntry>,
    lineup: (order: number?) -> NumberList,
    set_lineup: (ids: NumberList) -> (),
    add: (id: number) -> (),
    remove: (id: number) -> (),
    swap: (a: number, b: number) -> (),
    level_locked: (id: number) -> boolean,
    set_level_locked: (id: number, locked: boolean) -> (),
    restore: (hpPercent: number, apPercent: number) -> (),
    heal: () -> (),
    recalculate: (id: number) -> (),
    zenny: () -> number,
    set_zenny: (value: number) -> (),
}

export type Party = Record<Character> & PartyMethods

export type Inventory = {
    count: (category: number, id: number) -> number,
    set: (category: number, id: number, count: number) -> (),
    grant: (category: number, id: number, count: number) -> (),
    add: (category: number, id: number, count: number?) -> (),
    remove: (category: number, id: number, count: number?) -> (),
    notes: Record<NoteEntry>,
}

export type BattleState = {
    active: boolean,
    mode: number,
    turn: number,
    formation: number,
    boss: number,
    acting: number,
    target: number,
    enemy_count: number,
    party_count: number,
    battle_count: number,
    turn_count: number,
    turn_cursor: number,
}

export type BattleMethods = {
    state: () -> BattleState,
    start: (encounter: number) -> (),
    damage: (slot: number, amount: number) -> (),
    heal: (slot: number, amount: number) -> (),
    status: (slot: number, mask: number, enabled: boolean) -> (),
    order: (index: number) -> number,
    swap_turns: (a: number, b: number) -> (),
}

export type Battle = Record<Combatant> & BattleMethods

export type Position = {
    x: number,
    y: number,
    z: number,
    facing: number,
    flags: number,
}

export type FieldExtra = {
    area: number,
    previous: number,
    mode: number,
    request: number,
    scenario: number,
    step: number,
    controls: number,
    walk_flags: number,
    bgm: number,
    muted: number,
    steps: number,
    water: number,
}

export type FieldState = Position & FieldExtra

export type FieldMethods = {
    actors: Record<Position>,
    warp: (area: number, x: number, y: number, facing: number?) -> (),
}

export type Field = Singleton<FieldState> & FieldMethods

export type Bits = {
    get: (index: number) -> boolean,
    set: (index: number, value: boolean) -> (),
}

export type FlagCollections = {
    story: Bits,
    chests: Bits,
}

export type FlagsApi = Bits & FlagCollections

export type GameTime = {
    hours: number,
    minutes: number,
    seconds: number,
    ticks: number,
}

export type TimeMethods = {
    frame: () -> number,
}

export type TimeApi = Singleton<GameTime> & TimeMethods

export type TimerCallback = (tick: number) -> ()
export type Timer = (frames: number, callback: TimerCallback) -> number

export type TimersApi = {
    after: Timer,
    every: Timer,
    cancel: (id: number) -> (),
}

export type MasterFlags = {
    met: number,
    apprenticed: number,
}

export type MastersExtra = {
    flags: Record<MasterFlags>,
}

export type MastersApi = Record<Fields> & MastersExtra

export type GeneEntry = {
    cost: number,
}

export type GenesExtra = {
    unlocked: (id: number) -> boolean,
    unlock: (id: number, enabled: boolean?) -> (),
}

export type GenesApi = Record<GeneEntry> & GenesExtra

export type FishingRecord = {
    record: number,
}

export type FairyState = {
    count: number,
    culture: number,
    progress: number,
}

export type VictoryFacts = {
    fallen: number,
    wounded: number,
    turns: number,
    battle_count: number,
    enemy_count: number,
    party_count: number,
}

export type Hook = (...number) -> number
export type EventCallback = (...number) -> boolean?
export type FuncPreCallback = (...number) -> (number | boolean)?
export type FuncReplaceCallback = (original: Hook, ...number) -> number
export type FuncPostCallback = (result: number, ...number) -> number?
export type OpcodeCallback = (opcode: number, ctxAddr: number) -> (boolean | number)?
export type CustomEventCallback = (payload: CustomPayload) -> ()

export type FuncHandlers = {
    pre: FuncPreCallback?,
    replace: FuncReplaceCallback?,
    post: FuncPostCallback?,
}

export type Events = {
    on: (name: string, callback: EventCallback) -> (),
    filter: (name: string, callback: Hook) -> (),
    func: (name: string, handlers: FuncHandlers) -> (),
}

export type ApiInfo = {
    revision: number,
    has: (name: string) -> boolean,
}

export type RngStream = {
    next: (self: RngStream) -> number,
    float: (self: RngStream) -> number,
    int: (self: RngStream, low: number, high: number?) -> number,
    chance: (self: RngStream, probability: number) -> boolean,
}

export type RngFn = ((domain: string) -> RngStream) & ((low: number?, high: number?) -> number)

export type CoreMethods = {
    api: ApiInfo,
    toggle: (key: string, enabled: boolean) -> (),
    cap: (name: string, value: number) -> (),
    opcode: (op: number, callback: OpcodeCallback) -> (),
    log: (message: string, severity: LogSeverity?) -> (),
    rng: RngFn,
    emit: (event: string, payload: CustomPayload?) -> (),
    on_custom: (event: string, callback: CustomEventCallback) -> (),
    storage: StorageMap,
}

export type Core = Events & CoreMethods

export type ModsExtra = {
    settings: SettingsMap,
}

export type ModsGlobal = Core & ModsExtra

export type Change = (value: SettingValue, key: string) -> ()

export type Settings = {
    get: (key: string) -> SettingValue,
    set: (key: string, value: SettingValue) -> SettingValue,
    on_change: (key: string, callback: Change) -> (),
}

export type ModExtra = {
    settings: Settings,
    after: Timer,
    every: Timer,
    warn: (message: string) -> (),
    error: (message: string) -> (),
}

export type ModGlobal = Core & ModExtra

export type Widget = {
    type: string?,
    key: string,
    label: string,
    help: string?,
    parent: string?,
    placement: string?,
    menu_group: string?,
    order: number?,
    section: string?,
    default: SettingValue?,
    min: number?,
    max: number?,
    step: number?,
    unit: string?,
    options: StringList?,
    choices: StringList?,
    labels: StringList?,
    enabled_when: ConditionMap?,
    visible_when: ConditionMap?,
}

export type Control = (widget: Widget, callback: Change?) -> ()
export type Button = () -> ()
export type MenuCallback = Change | Button
export type HudCallback = (frame: number) -> ()
export type Rect = (x: number, y: number, w: number, h: number, color: number) -> ()
export type InputState = ((mask: number) -> boolean) & (() -> number)
export type MemoryRead = (address: number) -> number
export type MemoryWrite = (address: number, value: number) -> ()

export type DataRowPatch = {
    table: TableName,
    id: number,
    fields: Fields,
}

export type DataRowPatchList = { DataRowPatch }

export type DataApi = {
    get: (name: TableName, id: number) -> Fields,
    patch: (name: TableName, id: number, fields: Fields) -> (),
    apply: (rows: DataRowPatchList) -> (),
    has: (name: string) -> boolean,
    override: (name: string, id: number, bytes: string) -> (),
}

export type TextApi = {
    get: (id: string, fallback: string?) -> string?,
    patch: (id: string, value: string) -> (),
}

export type MenuApi = {
    register: (widget: Widget, callback: MenuCallback?) -> (),
    button: (widget: Widget, callback: Button) -> (),
    action: (key: string, callback: Button) -> (),
    toggle: Control,
    slider: Control,
    choice: Control,
    page: (widget: Widget) -> (),
    section: (widget: Widget) -> (),
}

export type UIApi = {
    hud: (callback: HudCallback) -> (),
    text: (x: number, y: number, value: string, color: number?, size: number?) -> (),
    rect: Rect,
    panel: Rect,
    bar: (x: number, y: number, w: number, h: number, fraction: number, color: number) -> (),
    toast: (message: string, style: ToastStyle?) -> (),
    menu: MenuApi,
}

export type InputApi = {
    held: InputState,
    pressed: InputState,
    released: InputState,
    rumble: (low: number, high: number, ms: number) -> (),
    bind: (mask: number, callback: Button) -> (),
}

export type AudioApi = {
    sfx: (id: number) -> (),
    play_se: (id: number) -> (),
    cue: (id: string) -> (),
    bgm: () -> number,
}

export type InternalsApi = {
    has: (path: string) -> boolean,
}

export type MemoryApi = {
    sym: (symbol: string) -> number,
    read_bytes: (address: number, size: number) -> string,
    write_bytes: (address: number, data: string) -> (),
    read_u8: MemoryRead,
    read_u16: MemoryRead,
    read_u32: MemoryRead,
    read_i16: MemoryRead,
    read_i32: MemoryRead,
    write_u8: MemoryWrite,
    write_u16: MemoryWrite,
    write_u32: MemoryWrite,
    write_i16: MemoryWrite,
    write_i32: MemoryWrite,
}

export type GameApi = {
    party: Party,
    inventory: Inventory,
    battle: Battle,
    field: Field,
    world: Field,
    flags: FlagsApi,
    time: TimeApi,
    timers: TimersApi,
    events: Events,
    shops: Record<Fields>,
    masters: MastersApi,
    genes: GenesApi,
    fishing: Record<FishingRecord>,
    fairy: Singleton<FairyState>,
    message: (value: string) -> (),
    cue: (id: string) -> (),
    set_flag: (id: number, value: boolean) -> (),
    victory: () -> VictoryFacts,
}

declare function require(path: string): unknown
declare mods: ModsGlobal
declare mod: ModGlobal
declare after: Timer
declare every: Timer
declare party: Party
declare inventory: Inventory
declare game: GameApi
declare data: DataApi
declare text: TextApi
declare ui: UIApi
declare input: InputApi
declare audio: AudioApi
declare internals: InternalsApi?
declare mem: MemoryApi?
