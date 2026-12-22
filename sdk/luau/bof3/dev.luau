--!strict
-- Safe typed wrappers for Dev Room extensions, console commands, and host introspection.

export type DevModule = {
    add_record: (spec: DevRoomRecordSpec, callback: EventCallback?) -> boolean,
    add_station: (spec: DevRoomStationSpec, callback: EventCallback?) -> boolean,
    register_command: (name: string, help: string, callback: ConsoleCommandCallback) -> boolean,
    host_info: () -> HostInfo?,
    get_setting: (id: string) -> string?,
    set_setting: (id: string, value: string) -> boolean,
    list_settings: () -> StringList,
}

local function add_record(spec: DevRoomRecordSpec, callback: EventCallback?): boolean
    return ui.dev_room.add_record(spec, callback)
end

local function add_station(spec: DevRoomStationSpec, callback: EventCallback?): boolean
    return ui.dev_room.add_station(spec, callback)
end

local function register_command(
    name: string,
    help: string,
    callback: ConsoleCommandCallback
): boolean
    if console == nil then
        return false
    end
    return console.register(name, help, callback)
end

local function host_info(): HostInfo?
    if host == nil then
        return nil
    end
    return host.info()
end

local function get_setting(id: string): string?
    if host == nil then
        return nil
    end
    return host.settings.get(id)
end

local function set_setting(id: string, value: string): boolean
    if host == nil then
        return false
    end
    return host.settings.set(id, value)
end

local function list_settings(): StringList
    if host == nil then
        return {}
    end
    return host.settings.list()
end

local Dev: DevModule = {
    add_record = add_record,
    add_station = add_station,
    register_command = register_command,
    host_info = host_info,
    get_setting = get_setting,
    set_setting = set_setting,
    list_settings = list_settings,
}

return table.freeze(Dev)
