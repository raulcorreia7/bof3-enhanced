-- BOF3 Enhanced Luau SDK type definitions.
-- Every API surface uses explicit named types (zero `any`, zero anonymous table types).

export type SettingValue = boolean | number | string
export type LogSeverity = "error" | "warn" | "info" | "debug" | "trace"
export type ToastStyle = "info" | "warn" | "warning" | "danger" | "error" | "success"
export type DrawKindName =
    "rect"
    | "text"
    | "border"
    | "gradient"
    | "line"
    | "circle"
    | "triangle"
    | "clip_push"
    | "clip_pop"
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
    | "dragon_forms"
    | "dragon_recipes"
    | "dragon_form_abilities"
    | "fishing_rods"
    | "fishing_trades"
    | "fairy_gifts"
    | "battle_learn_odds"

export type NumberList = { number }
export type StringList = { string }
export type Fields = { [string]: number }
export type SettingsMap = { [string]: SettingValue }
export type StorageEntry = boolean | number | string | { [string]: unknown }
export type StorageMap = { [string]: StorageEntry }
export type ConditionMap = { [string]: SettingValue }
export type SymbolMap = { [string]: number }

export type CustomScalar = boolean | number | string
export type CustomPayloadTable = { [string]: unknown }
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
    learn_ability: (id: number, ability: number) -> (),
    equip_ability: (id: number, ability: number) -> (),
    clear_abilities: (id: number) -> (),
    set_level: (id: number, level: number) -> (),
    set_master: (id: number, master: number) -> (),
    learn_master_skills: (id: number, master: number) -> (),
    join: (id: number) -> (),
    leave: (id: number) -> (),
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
    action_type: number,
    action_id: number,
    target: number,
    enemy_count: number,
    party_count: number,
    battle_count: number,
    turn_count: number,
    turn_cursor: number,
}

export type StatScaleSpec = {
    mult: number?,
    flat: number?,
    cap: number?,
}

export type EnemyResistanceMap = { [number]: number }

export type EnemyScaleSpec = {
    level: StatScaleSpec?,
    hp: StatScaleSpec?,
    ap: StatScaleSpec?,
    power: StatScaleSpec?,
    defense: StatScaleSpec?,
    agility: StatScaleSpec?,
    intelligence: StatScaleSpec?,
    phys_out_mult: number?,
    phys_in_mult: number?,
    mag_out_mult: number?,
    mag_in_mult: number?,
    ability_power_mult: number?,
    ap_cost_mult: number?,
    resistances: EnemyResistanceMap?,
    hit_rate_delta: number?,
    evasion_rate_delta: number?,
    crit_rate_delta: number?,
    counter_rate_delta: number?,
    phase_override: number?,
    exp_mult: number?,
    zenny_mult: number?,
    exp_flat: number?,
    zenny_flat: number?,
    drop_item_id: number?,
    drop_rate: number?,
    steal_item_id: number?,
    steal_rate: number?,
}

export type EnemySpawnOptions = {
    slot: number?,
    x: number?,
    y: number?,
    scale: EnemyScaleSpec?,
}

export type BattleMethods = {
    state: () -> BattleState,
    start: (encounter: number) -> (),
    start_formation: (area: number, formation: number) -> (),
    end_battle: (result: number?) -> (),
    refill_ap: () -> (),
    damage: (slot: number, amount: number) -> (),
    heal: (slot: number, amount: number) -> (),
    status: (slot: number, mask: number, enabled: boolean) -> (),
    order: (index: number) -> number,
    swap_turns: (a: number, b: number) -> (),
    scale_enemy: (enemyId: number, spec: EnemyScaleSpec) -> (),
    get_enemy_scale: (enemyId: number?) -> EnemyScaleSpec?,
    clear_enemy_scale: (enemyId: number?) -> boolean,
    spawn_enemy: (enemyId: number, options: EnemySpawnOptions?) -> number,
    pending_spawns: () -> number,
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
    map_width: number,
    map_height: number,
}

export type FieldState = Position & FieldExtra

export type FieldMethods = {
    actors: Record<Position>,
    warp: (area: number, x: number, y: number, facing: number?) -> (),
    spawn_actor: (rawId: number, x: number?, y: number?, z: number?, vx: number?, selection: number?) -> (),
    hide_actor: (slot: number, hidden: boolean) -> (),
    interact_actor: (slot: number) -> (),
    warp_to_actor: (slot: number) -> (),
    bring_actor: (slot: number) -> (),
}

export type Field = Singleton<FieldState> & FieldMethods

export type Bits = {
    get: (index: number) -> boolean,
    set: (index: number, value: boolean) -> (),
}

export type FlagCollections = {
    story: Bits,
    chests: Bits,
    search_spots: Bits,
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

export type ModSummary = {
    id: string,
    version: string,
}

export type ModSummaryList = { ModSummary }

export type HookSummary = {
    filters: StringList,
    events: StringList,
    func_pre: StringList,
    func_replace: StringList,
    func_post: StringList,
    opcodes: NumberList,
    tables: StringList,
}

export type ExportCallback = (...unknown) -> unknown
export type ConsoleCommandCallback = (args: string) -> string?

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
    on: (name: string, callback: EventCallback) -> number,
    off: (handle: number) -> boolean,
    filter: (name: string, callback: Hook) -> number,
    func: (name: string, handlers: FuncHandlers) -> number,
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
    get_cap: (name: string) -> number?,
    opcode: (op: number, callback: OpcodeCallback) -> number,
    hooks: () -> HookSummary,
    save_storage: () -> (),
    mods: () -> ModSummaryList,
    export: (name: string, callback: ExportCallback) -> (),
    call: (modId: string, name: string, ...unknown) -> unknown,
    has_export: (modId: string, name: string) -> boolean,
    list_exports: (modId: string) -> StringList,
    read_asset: (path: string, offset: number?, length: number?) -> string?,
    list_assets: (prefix: string?) -> StringList,
    reload: (id: string?) -> boolean,
    log: (message: string, severity: LogSeverity?) -> (),
    rng: RngFn,
    emit: (event: string, payload: CustomPayload?) -> (),
    on_custom: (event: string, callback: CustomEventCallback) -> number,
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

export type DrawCommandSpec = {
    kind: DrawKindName?,
    x: number,
    y: number,
    w: number?,
    h: number?,
    x2: number?,
    y2: number?,
    x3: number?,
    y3: number?,
    color: number?,
    color2: number?,
    color3: number?,
    color4: number?,
    alpha: number?,
    thickness: number?,
    rounding: number?,
    text: string?,
    bold: boolean?,
    outline: boolean?,
}

export type ViewportInfo = {
    width: number,
    height: number,
    safe_x: number,
    safe_y: number,
    safe_w: number,
    safe_h: number,
    dpi: number,
}

export type DevRoomRecordSpec = {
    id: string,
    tab: number?,
    label: string,
    summary: string?,
    detail: string?,
    action_label: string?,
}

export type DevRoomStationSpec = {
    id: string,
    room: number?,
    x: number,
    y: number,
    label: string,
    detail: string?,
}

export type DevRoomApi = {
    add_record: (spec: DevRoomRecordSpec, callback: EventCallback?) -> boolean,
    add_station: (spec: DevRoomStationSpec, callback: EventCallback?) -> boolean,
}

export type DataStage = "settings" | "data" | "data-updates" | "data-final-fixes" | "control"
export type PrototypeScalar = boolean | number | string
export type PrototypeValue = PrototypeScalar | PrototypeTable | PrototypeArray
export type PrototypeArray = { PrototypeValue }
export type PrototypeTable = { [string]: PrototypeValue }
export type PrototypeFields = PrototypeTable
export type PrototypePatch = PrototypeTable
export type PrototypeId = number | string
export type PrototypeDomain = { [PrototypeId]: PrototypeTable }
export type PrototypeRaw = { [string]: PrototypeDomain }
export type PrototypeEntry = PrototypeTable
export type PrototypeEntryList = { PrototypeEntry }
export type PrototypeChangeKind = "created" | "updated" | "removed" | "restored"

export type PrototypeChangeEvent = {
    kind: PrototypeChangeKind,
    category: string,
    id: string,
    generation: number,
    fields: PrototypeTable?,
}

export type PrototypeChangeCallback = (change: PrototypeChangeEvent) -> ()

export type DataRowPatch = {
    table: TableName,
    id: number,
    fields: Fields,
}

export type DataRowPatchList = { DataRowPatch }

export type DataApi = {
    stage: DataStage,
    raw: PrototypeRaw,
    extend: (entries: PrototypeEntryList) -> (),
    get: (name: string, id: PrototypeId) -> PrototypeTable?,
    patch: (name: string, id: PrototypeId, fields: PrototypePatch) -> boolean,
    remove: (name: string, id: PrototypeId) -> boolean,
    restore: (name: string, id: PrototypeId) -> boolean,
    ids: (name: string) -> StringList,
    categories: () -> StringList,
    apply: (rows: DataRowPatchList) -> (),
    has: (name: string) -> boolean,
    count: (name: string?) -> number,
    generation: () -> number,
    on_change: (callback: PrototypeChangeCallback) -> number,
    row_size: (name: string) -> number,
    tables: () -> StringList,
    override: (name: string, id: number, bytes: string) -> (),
}

export type RuleStage = "before" | "resolve" | "after"
export type RuleParamMap = { [string]: number }
export type RuleCallback = (value: number, cancelled: boolean) -> (number, boolean)

export type RuleEntryInfo = {
    id: string,
    stage: RuleStage,
    priority: number,
    owner: string,
}

export type RuleEntryList = { RuleEntryInfo }
export type RuleListResult = StringList | RuleEntryList

export type RulesApi = {
    param: (name: string) -> number?,
    tag: () -> string?,
    add: (pipeline: string, ruleId: string, stage: RuleStage, priority: number, fn: RuleCallback) -> (),
    remove: (pipeline: string, ruleId: string) -> boolean,
    execute: (pipeline: string, value: number, tag: string?, params: RuleParamMap?) -> (number, boolean),
    list: (pipeline: string?) -> RuleListResult,
}

export type RemoteValue = PrototypeScalar | RemoteTable | RemoteArray
export type RemoteArray = { RemoteValue }
export type RemoteTable = { [string]: RemoteValue }
export type RemoteFn = (...RemoteValue) -> ...RemoteValue
export type RemoteInterfaceMap = { [string]: RemoteFn }
export type RemoteMethodAllowlist = { [string]: boolean }
export type RemoteInterfacesTable = { [string]: RemoteMethodAllowlist }

export type RemoteApi = {
    add_interface: (name: string, methods: RemoteInterfaceMap) -> (),
    remove_interface: (name: string) -> boolean,
    call: (name: string, fnName: string, ...RemoteValue) -> ...RemoteValue,
    interfaces: () -> RemoteInterfacesTable,
}

export type CommandInvocation = {
    name: string,
    parameter: string,
}

export type CommandCallback = (command: CommandInvocation) -> string?
export type CommandHelpMap = { [string]: string }

export type CommandsApi = {
    add_command: (name: string, help: string, fn: CommandCallback) -> (),
    remove_command: (name: string) -> boolean,
    list: () -> CommandHelpMap,
    call: (name: string, parameter: string?) -> string?,
}

export type ModVersionChange = {
    old_version: string?,
    new_version: string?,
}

export type ModChangesMap = { [string]: ModVersionChange }

export type ConfigurationChangeEvent = {
    mod_changes: ModChangesMap,
    mod_startup_settings_changed: boolean,
}

export type NthTickEvent = {
    tick: number,
    nth_tick: number,
}

export type LifecycleCallback = () -> ()
export type ConfigurationChangedCallback = (event: ConfigurationChangeEvent) -> ()
export type NthTickCallback = (event: NthTickEvent) -> ()

export type ScriptApi = {
    on_init: (fn: LifecycleCallback?) -> (),
    on_load: (fn: LifecycleCallback?) -> (),
    on_configuration_changed: (fn: ConfigurationChangedCallback?) -> (),
    on_nth_tick: (interval: number, fn: NthTickCallback?) -> (),
}

export type TableMap<K, V> = { [K]: V }
export type SortedPairsIterator<K, V> = () -> (K?, V?)

export type UtilApi = {
    deepcopy: <T>(value: T) -> T,
    sorted_pairs: <K, V>(tbl: TableMap<K, V>) -> SortedPairsIterator<K, V>,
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

export type DrawCommandList = { DrawCommandSpec }

export type UILayerApi = {
    set: (id: string, commands: DrawCommandList, zOrder: number?) -> (),
    clear: (id: string) -> (),
}

export type UIApi = {
    hud: (callback: HudCallback) -> (),
    text: (x: number, y: number, value: string, color: number?, size: number?) -> (),
    rect: Rect,
    panel: Rect,
    bar: (x: number, y: number, w: number, h: number, fraction: number, color: number) -> (),
    draw_ex: (command: DrawCommandSpec) -> (),
    border: (
        x: number,
        y: number,
        w: number,
        h: number,
        color: number,
        thickness: number?,
        rounding: number?,
        alpha: number?
    ) -> (),
    gradient: (
        x: number,
        y: number,
        w: number,
        h: number,
        tl: number,
        tr: number,
        br: number,
        bl: number,
        alpha: number?
    ) -> (),
    line: (
        x1: number,
        y1: number,
        x2: number,
        y2: number,
        color: number,
        thickness: number?,
        alpha: number?
    ) -> (),
    circle: (x: number, y: number, radius: number, color: number, alpha: number?) -> (),
    triangle: (
        x1: number,
        y1: number,
        x2: number,
        y2: number,
        x3: number,
        y3: number,
        color: number,
        alpha: number?
    ) -> (),
    clip_push: (x: number, y: number, w: number, h: number) -> (),
    clip_pop: () -> (),
    viewport: () -> ViewportInfo,
    measure_text: (text: string, size: number?, bold: boolean?) -> (number, number),
    dev_room: DevRoomApi,
    toast: (message: string, style: ToastStyle?, key: string?, duration: number?) -> (),
    toast_upsert: (key: string, message: string, style: ToastStyle?, duration: number?) -> (),
    toast_dismiss: (key: string) -> (),
    layer_set: (id: string, commands: DrawCommandList, zOrder: number?) -> (),
    layer_clear: (id: string) -> (),
    layer: UILayerApi,
    menu: MenuApi,
}

export type InputApi = {
    held: InputState,
    pressed: InputState,
    released: InputState,
    rumble: (low: number, high: number, ms: number) -> (),
    suppress: (mask: number) -> (),
    inject: (mask: number) -> (),
    bind: (mask: number, callback: Button) -> number,
}

export type AudioApi = {
    sfx: (id: number) -> (),
    play_se: (id: number) -> (),
    cue: (id: string) -> (),
    bgm: () -> number,
    play_bgm: (track: number, level: number?, shape: number?) -> (),
    stop_bgm: () -> (),
    set_muted: (muted: boolean) -> (),
}

export type HostInfo = {
    version: string,
    region: string,
    serial: string,
    developer_mode: boolean,
    vanilla: boolean,
    hardcore: boolean,
}

export type HostSettingsApi = {
    get: (id: string) -> string?,
    set: (id: string, value: string) -> boolean,
    list: () -> StringList,
}

export type HostApi = {
    info: () -> HostInfo,
    settings: HostSettingsApi,
}

export type ConsoleApi = {
    register: (name: string, help: string, callback: ConsoleCommandCallback) -> boolean,
}

export type RenderRegionName =
    "default"
    | "mine"
    | "woods"
    | "road"
    | "camp"
    | "water"
    | "desert"
    | "battle"
    | "map"
    | "outdoor"
    | "outdoor_battle"

export type RenderLightSpace = "screen" | "world" | "actor"

export type RenderSpellRule = {
    suppress: boolean?,
    gain: number?,
    color_tint: number?,
    tint: number?,
}

export type RenderAtmosphereSpec = {
    region: (RenderRegionName | number)?,
    day_phase: number?,
    sun_azimuth: number?,
    radiance_gain: number?,
    radiance_reach: number?,
    shadow_strength: number?,
    ao_strength: number?,
    rim_strength: number?,
    shaft_strength: number?,
    fog_density: number?,
    fog_color: number?,
    weather: number?,
    color_grade: number?,
    ambient_particles: boolean?,
    environment_light: boolean?,
    water_effects: boolean?,
    mist: boolean?,
    scene_detail: boolean?,
    glow_colors: NumberList?,
}

export type RenderDynamicLightSpec = {
    id: number?,
    space: (RenderLightSpace | number)?,
    x: number?,
    y: number?,
    radius: number?,
    intensity: number?,
    color_rgb: number?,
    color: number?,
    flicker_amp: number?,
    flicker_hz: number?,
    enabled: boolean?,
}

export type RenderVramLightRuleSpec = {
    page: number,
    clut: number?,
    u0: number?,
    v0: number?,
    u1: number?,
    v1: number?,
    color_rgb: number?,
    color: number?,
    gain: number?,
    threshold: number?,
    battle_only: boolean?,
    field_only: boolean?,
}

export type RenderMaterialProfile = {
    roughness: number?,
    metallic: number?,
    normal_strength: number?,
    specular_strength: number?,
    emissive_gain: number?,
    rim_gain: number?,
    ao_gain: number?,
    albedo_tint: number?,
}

export type RenderLightingApi = {
    set_spell_rule: (module_id: number, rule: RenderSpellRule) -> (),
    clear_spell_rule: (module_id: number) -> (),
    clear_spell_rules: () -> (),
    set_glow_colors: (colors: NumberList) -> (),
}

export type RenderAtmosphereApi = {
    get: () -> RenderAtmosphereSpec,
    override: (patch: RenderAtmosphereSpec) -> (),
    clear: () -> (),
    set_area_profile: (area_id: number, patch: RenderAtmosphereSpec) -> (),
    clear_area_profile: (area_id: number) -> (),
}

export type RenderLightsApi = {
    add_emitter: (spec: RenderDynamicLightSpec) -> number,
    update_emitter: (id: number, spec: RenderDynamicLightSpec) -> boolean,
    remove_emitter: (id: number) -> boolean,
    clear: () -> (),
    add_vram_rule: (spec: RenderVramLightRuleSpec) -> number,
    clear_vram_rules: () -> (),
}

export type RenderMaterialsApi = {
    set_profile: (key: string, mat: RenderMaterialProfile) -> (),
    clear_profile: (key: string) -> (),
    clear_profiles: () -> (),
    reload: () -> (),
}

export type RenderApi = {
    lighting: RenderLightingApi,
    atmosphere: RenderAtmosphereApi,
    lights: RenderLightsApi,
    materials: RenderMaterialsApi,
}

export type InternalsApi = {
    has: (path: string) -> boolean,
}

export type MemoryApi = {
    sym: (symbol: string) -> number,
    symbols: () -> SymbolMap,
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

export type GameLimitsApi = {
    get: (key: string, defaultValue: number?) -> number,
    set: (key: string, value: number) -> (),
    clear: (key: string?) -> (),
    all: () -> Fields,
}

export type GameTablesApi = {
    count: (name: string, defaultValue: number?) -> number,
    set_count: (name: string, count: number) -> (),
    has: (name: string) -> boolean,
}

export type GameEntityAttrs = { [string]: number }

export type GameEntitySnapshot = {
    id: string,
    kind: string,
    active: boolean,
    hp: number,
    max_hp: number,
    ap: number,
    max_ap: number,
    exp: number,
    zenny: number,
    level: number,
    attrs: GameEntityAttrs,
}

export type GameEntitySpec = {
    kind: string?,
    active: boolean?,
    hp: number?,
    max_hp: number?,
    ap: number?,
    max_ap: number?,
    exp: number?,
    zenny: number?,
    level: number?,
    attrs: GameEntityAttrs?,
}

export type GameEntityList = { GameEntitySnapshot }

export type GameEntitiesApi = {
    get: (id: string) -> GameEntitySnapshot?,
    set: (id: string, spec: GameEntitySpec) -> (),
    remove: (id: string) -> boolean,
    count: () -> number,
    list: () -> GameEntityList,
    clear: () -> (),
}

export type GameApi = {
    party: Party,
    inventory: Inventory,
    battle: Battle,
    field: Field,
    world: Field,
    camera: Singleton<Fields>,
    scenario: Singleton<Fields>,
    flags: FlagsApi,
    time: TimeApi,
    timers: TimersApi,
    events: Events,
    shops: Record<Fields>,
    masters: MastersApi,
    genes: GenesApi,
    fishing: Record<FishingRecord>,
    fairy: Singleton<FairyState>,
    limits: GameLimitsApi,
    tables: GameTablesApi,
    entities: GameEntitiesApi,
    message: (value: string) -> (),
    cue: (id: string) -> (),
    set_flag: (id: number, value: boolean) -> (),
    victory: () -> VictoryFacts,
}

export type StructuredEventData = {
    kind: string,
    cue: number,
    category: number,
    style: number,
    intensity: number,
    spell_id: number,
    element_mask: number,
    ability_category: number,
    power: number,
    combo_step: number,
    actor_slot: number,
    surface_type: number,
    aoe: boolean,
    boss_flag: boolean,
    damage_ratio: number,
}
export type StructuredEventCallback = (event: StructuredEventData) -> ()

export type EventsApi = {
    on: (kind: string, callback: StructuredEventCallback) -> number,
    off: (handle: number) -> boolean,
}

export type HapticKeyframe = {
    low: number?,
    high: number?,
    trigger_left: number?,
    trigger_right: number?,
    shake_amp: number?,
    ms: number?,
    duration_ms: number?,
}
export type HapticKeyframeList = { HapticKeyframe }

export type HapticEnvelopeSpec = {
    priority: number?,
    cooldown_ms: number?,
    intensity: number?,
    duck_background: boolean?,
    keyframes: HapticKeyframeList,
}

export type HapticsApi = {
    play: (profile_or_spec: string | HapticEnvelopeSpec, scale: number?) -> (),
}

export type LightingPulseSpec = {
    preset: string?,
    space: (string | number)?,
    x: number?,
    y: number?,
    radius: number?,
    intensity: number?,
    peak_intensity: number?,
    color: number?,
    color_rgb: number?,
    duration: number?,
    duration_sec: number?,
    attack: number?,
    attack_sec: number?,
    decay: number?,
    decay_power: number?,
    flicker_amp: number?,
    flicker_hz: number?,
    scale: number?,
}

export type ParticleKindName =
    "rain"
    | "rain_splash"
    | "snow"
    | "firefly"
    | "ember"
    | "desert_sand"
    | "chrysm_sparkle"
    | "leaf_petal"
    | "flame_cinder"
    | "frost_shard"
    | "arcane_spark"
    | "holy_mote"
    | "aura_mote"
    | "shimmer_glint"
    | "light_beam"
    | "star_glimmer"
    | "slash_arc"
    | "impact_ring"
    | "claw_rend"
    | "lightning_bolt"
    | "venom_bubble"
    | "void_wisp"
    | "rock_debris"
    | "water_droplet"
    | "sacred_sigil"
    | "status_spiral"
    | "sound_wave"
    | "shield_hex"

export type WeatherSpec = {
    preset: string?,
    intensity: number?,
    wind_x: number?,
    wind_y: number?,
    tint: number?,
    tint_rgb: number?,
    light_gain: number?,
    enabled: boolean?,
}

export type WeatherApi = {
    set: (spec_or_preset: string | WeatherSpec) -> (),
    clear: () -> (),
    get: (area_id: number?) -> WeatherSpec,
    set_area: (area_id: number, spec_or_preset: string | WeatherSpec) -> (),
    clear_area: (area_id: number) -> (),
}

export type ParticleEmitSpec = {
    kind: (ParticleKindName | string)?,
    layer: ("effect" | "effect_front")?,
    count: number?,
    origin_x: number?,
    origin_y: number?,
    spread_x: number?,
    spread_y: number?,
    speed: number?,
    size: number?,
    life_sec: number?,
    emissive: number?,
    color: number?,
    color_rgb: number?,
    end_color: number?,
    end_color_rgb: number?,
    alpha_scale: number?,
    angle: number?,
    dir_angle_rad: number?,
    cone: number?,
    cone_half_angle_rad: number?,
    gravity: number?,
    drag: number?,
    velocity_aligned: boolean?,
    world_anchored: boolean?,
    animated_lifetime: boolean?,
}

export type ParticlesApi = {
    emit: (spec: ParticleEmitSpec) -> number,
    clear: () -> (),
    count: () -> number,
}

export type LightingApi = {
    pulse: (spec: LightingPulseSpec) -> number,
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
declare host: HostApi?
declare console: ConsoleApi?
declare render: RenderApi?
declare weather: WeatherApi
declare particles: ParticlesApi
declare events: EventsApi
declare haptics: HapticsApi
declare lighting: LightingApi
declare rules: RulesApi
declare remote: RemoteApi
declare commands: CommandsApi
declare script: ScriptApi
declare util: UtilApi
declare internals: InternalsApi?
declare mem: MemoryApi?
