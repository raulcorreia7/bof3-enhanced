--!strict
-- Rich 2D HUD building blocks over `ui.draw_ex`, `ui.border`, `ui.gradient`, and clipping.

export type PanelBoxSpec = {
    x: number,
    y: number,
    width: number,
    height: number,
    bg_color: number?,
    border_color: number?,
    alpha: number?,
    rounding: number?,
    thickness: number?,
    title: string?,
    title_color: number?,
    title_size: number?,
}

export type ProgressBarSpec = {
    x: number,
    y: number,
    width: number,
    height: number,
    fraction: number,
    bg_color: number?,
    fill_start: number?,
    fill_end: number?,
    border_color: number?,
    alpha: number?,
    label: string?,
    label_color: number?,
}

export type BadgeSpec = {
    x: number,
    y: number,
    text: string,
    bg_color: number?,
    text_color: number?,
    border_color: number?,
    size: number?,
    alpha: number?,
}

export type TooltipSpec = {
    x: number,
    y: number,
    text: string,
    bg_color: number?,
    border_color: number?,
    text_color: number?,
    size: number?,
    alpha: number?,
}

export type CanvasModule = {
    panel_box: (spec: PanelBoxSpec) -> (),
    progress_bar: (spec: ProgressBarSpec) -> (),
    badge: (spec: BadgeSpec) -> (),
    tooltip: (spec: TooltipSpec) -> (),
    divider: (x: number, y: number, width: number, color: number?, alpha: number?) -> (),
    clip_scope: (x: number, y: number, width: number, height: number, draw_fn: Button) -> (),
}

local function panel_box(spec: PanelBoxSpec): ()
    local bg: number = if spec.bg_color ~= nil then spec.bg_color else 0x121826
    local border: number = if spec.border_color ~= nil then spec.border_color else 0x5A7AB8
    local alpha: number = if spec.alpha ~= nil then spec.alpha else 220
    local rounding: number = if spec.rounding ~= nil then spec.rounding else 8
    local thickness: number = if spec.thickness ~= nil then spec.thickness else 1.5
    ui.draw_ex({
        kind = "rect",
        x = spec.x,
        y = spec.y,
        w = spec.width,
        h = spec.height,
        color = bg,
        alpha = alpha,
        rounding = rounding,
    })
    ui.border(spec.x, spec.y, spec.width, spec.height, border, thickness, rounding, alpha)
    if spec.title ~= nil and spec.title ~= "" then
        local title_size: number = if spec.title_size ~= nil then spec.title_size else 18
        local title_color: number = if spec.title_color ~= nil then spec.title_color else 0xE5C07B
        ui.draw_ex({
            kind = "text",
            x = spec.x + 12,
            y = spec.y + 8,
            w = 0,
            h = title_size,
            color = title_color,
            text = spec.title,
            bold = true,
            outline = true,
            alpha = 255,
        })
    end
end

local function progress_bar(spec: ProgressBarSpec): ()
    local bg: number = if spec.bg_color ~= nil then spec.bg_color else 0x1B2233
    local fill_start: number = if spec.fill_start ~= nil then spec.fill_start else 0x61AFEF
    local fill_end: number = if spec.fill_end ~= nil then spec.fill_end else 0x98C379
    local border: number = if spec.border_color ~= nil then spec.border_color else 0x4A5B7A
    local alpha: number = if spec.alpha ~= nil then spec.alpha else 240
    local clamped: number = math.clamp(spec.fraction, 0, 1)
    local fill_w: number = math.floor(spec.width * clamped)
    ui.draw_ex({
        kind = "rect",
        x = spec.x,
        y = spec.y,
        w = spec.width,
        h = spec.height,
        color = bg,
        alpha = alpha,
        rounding = 4,
    })
    if fill_w > 0 then
        ui.gradient(
            spec.x,
            spec.y,
            fill_w,
            spec.height,
            fill_start,
            fill_end,
            fill_end,
            fill_start,
            alpha
        )
    end
    ui.border(spec.x, spec.y, spec.width, spec.height, border, 1, 4, alpha)
    if spec.label ~= nil and spec.label ~= "" then
        local color: number = if spec.label_color ~= nil then spec.label_color else 0xFFFFFF
        local font_size: number = math.max(12, spec.height - 6)
        ui.draw_ex({
            kind = "text",
            x = spec.x + 8,
            y = spec.y + 2,
            w = 0,
            h = font_size,
            color = color,
            text = spec.label,
            bold = false,
            outline = true,
            alpha = 255,
        })
    end
end

local function badge(spec: BadgeSpec): ()
    local size: number = if spec.size ~= nil then spec.size else 14
    local bg: number = if spec.bg_color ~= nil then spec.bg_color else 0x26324A
    local fg: number = if spec.text_color ~= nil then spec.text_color else 0xFFFFFF
    local border: number = if spec.border_color ~= nil then spec.border_color else 0x61AFEF
    local alpha: number = if spec.alpha ~= nil then spec.alpha else 235
    local tw: number, th: number = ui.measure_text(spec.text, size, true)
    local pad_x: number = 10
    local pad_y: number = 4
    local w: number = math.ceil(tw + pad_x * 2)
    local h: number = math.ceil(th + pad_y * 2)
    ui.draw_ex({
        kind = "rect",
        x = spec.x,
        y = spec.y,
        w = w,
        h = h,
        color = bg,
        alpha = alpha,
        rounding = 6,
    })
    ui.border(spec.x, spec.y, w, h, border, 1, 6, alpha)
    ui.draw_ex({
        kind = "text",
        x = spec.x + pad_x,
        y = spec.y + pad_y,
        w = 0,
        h = size,
        color = fg,
        text = spec.text,
        bold = true,
        outline = true,
        alpha = 255,
    })
end

local function tooltip(spec: TooltipSpec): ()
    local size: number = if spec.size ~= nil then spec.size else 15
    local bg: number = if spec.bg_color ~= nil then spec.bg_color else 0x0E131F
    local border: number = if spec.border_color ~= nil then spec.border_color else 0xE5C07B
    local fg: number = if spec.text_color ~= nil then spec.text_color else 0xFFFFFF
    local alpha: number = if spec.alpha ~= nil then spec.alpha else 240
    local tw: number, th: number = ui.measure_text(spec.text, size, false)
    local w: number = math.ceil(tw + 18)
    local h: number = math.ceil(th + 10)
    panel_box({
        x = spec.x,
        y = spec.y,
        width = w,
        height = h,
        bg_color = bg,
        border_color = border,
        alpha = alpha,
        rounding = 5,
    })
    ui.draw_ex({
        kind = "text",
        x = spec.x + 9,
        y = spec.y + 5,
        w = 0,
        h = size,
        color = fg,
        text = spec.text,
        bold = false,
        outline = true,
        alpha = 255,
    })
end

local function divider(x: number, y: number, width: number, color: number?, alpha: number?): ()
    ui.line(x, y, x + width, y, if color ~= nil then color else 0x4A5B7A, 1, alpha or 200)
end

local function clip_scope(x: number, y: number, width: number, height: number, draw_fn: Button): ()
    ui.clip_push(x, y, width, height)
    local ok: boolean = pcall(draw_fn)
    ui.clip_pop()
    assert(ok, "clip_scope draw callback failed")
end

local Canvas: CanvasModule = {
    panel_box = panel_box,
    progress_bar = progress_bar,
    badge = badge,
    tooltip = tooltip,
    divider = divider,
    clip_scope = clip_scope,
}

return table.freeze(Canvas)
