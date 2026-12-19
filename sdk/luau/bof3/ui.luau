--!strict
-- Typed overlay toast and HUD bar helpers over the host `ui` API.

export type ToastBanner = {
    message: string,
    style: ToastStyle,
}

export type BarSpec = {
    x: number,
    y: number,
    width: number,
    height: number,
    color: number,
}

export type UIModule = {
    toast: (message: string, style: ToastStyle?) -> (),
    info: (message: string) -> (),
    warn: (message: string) -> (),
    danger: (message: string) -> (),
    success: (message: string) -> (),
    banner: (spec: ToastBanner) -> (),
    bar: (spec: BarSpec, current: number, maximum: number) -> (),
}

local function toast(message: string, style: ToastStyle?): ()
    ui.toast(message, style)
end

local function info(message: string): ()
    ui.toast(message, "info")
end

local function warn(message: string): ()
    ui.toast(message, "warn")
end

local function danger(message: string): ()
    ui.toast(message, "danger")
end

local function success(message: string): ()
    ui.toast(message, "success")
end

local function banner(spec: ToastBanner): ()
    ui.toast(spec.message, spec.style)
end

local function bar(spec: BarSpec, current: number, maximum: number): ()
    if maximum <= 0 then
        ui.bar(spec.x, spec.y, spec.width, spec.height, 0, spec.color)
        return
    end
    local fraction: number = math.clamp(current / maximum, 0, 1)
    ui.bar(spec.x, spec.y, spec.width, spec.height, fraction, spec.color)
end

local UI: UIModule = {
    toast = toast,
    info = info,
    warn = warn,
    danger = danger,
    success = success,
    banner = banner,
    bar = bar,
}

return table.freeze(UI)
