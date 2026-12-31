"use strict";

const $ = (id: string): any => document.getElementById(id);
const show = (id: string, on: boolean) => {
  $(id).hidden = !on;
};
const text = (id: string, message: string) => {
  $(id).textContent = message;
};
const pressed = (button: Element, on: boolean) => button.setAttribute("aria-pressed", String(on));
const label = (i: number) => (i ? "B" : "A");
const clamp = (x: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, x));
function accessKey(): string {
  const local = (document.querySelector("meta[name=preview]") as HTMLMetaElement | null)?.content || "";
  if (local) return local;
  if (location.hash.startsWith("#key=")) {
    const key = location.hash.slice(5);
    history.replaceState(null, "", location.pathname);
    try {
      sessionStorage.setItem("preview", key);
    } catch {
      /* Session storage is optional. */
    }
    return key;
  }
  try {
    return sessionStorage.getItem("preview") || "";
  } catch {
    return "";
  }
}
const token = accessKey();
const format = new Intl.NumberFormat("en");
let data: any,
  specs: Map<string, any>,
  page: string,
  study = 0,
  selection: any[] = [],
  values: Array<Record<string, any>> = [];
let revision = 0,
  rendering = 0,
  resolved = 0,
  dirty = false,
  onlyChanged = false;
let action = 120,
  pinned: any = null,
  casting = false;
const style = [0, 0],
  crestStyle = [0, 2],
  statusDensity = [1, 3];
const density = [2, 2],
  motion = [false, true],
  imports: any[] = [],
  summaries: any[] = [];
const setup = () => page === "settings" || page === "mods";
const effects = () => page === "effects";
const scenes = () => ["scenes", "settings", "mods"].includes(page);
const settingId = (k: string) => k.includes(".") ? k : "video." + k;
const overrides = (p: Record<string, any>) => Object.fromEntries(Object.entries(p).map(([k, v]) => [settingId(k), v]));
const base = {
  look_preset: "modern_hd",
  scene_preset: "diorama",
  internal_res: "2",
  widescreen: "auto",
  motion_interpolation: "smooth",
};
type StudyRow = [string, string, string, Record<string, string>, Record<string, string>, string, string?];
const studies: StudyRow[] = [
  [
    "Scene lighting",
    "Vanilla to Diorama",
    "mine",
    { scene_preset: "vanilla" },
    {},
    "Look at the two lanterns and the shadows under the miners. Both sides use the same camera and output filter.",
  ],
  [
    "Look presets",
    "Original to Modern HD",
    "crystal",
    { look_preset: "vanilla" },
    { look_preset: "modern_hd" },
    "Compare the original frame and Modern HD. Both use the Vanilla scene. Try any Look on either side.",
  ],
  [
    "Pose shadows",
    "Tail and footsteps",
    "path",
    { soft_shadows: "off", contact_shadows: "off" },
    { shadow_strength: "160" },
    "Inspect the gap below the tail. Compare the direction and softness under each moving character.",
  ],
  [
    "Local lights",
    "Crystal and key",
    "crystal",
    { soft_shadows: "off", pbr_shading: "off" },
    { soft_shadows: "high", pbr_shading: "strong" },
    "Follow the side of the crystal nearest the light. The direct light and its shadow depend on the depth and the sources in view.",
  ],
  [
    "Radiance Cascades",
    "Indirect light",
    "mine",
    { radiance_cascades: "off" },
    { radiance_all_lighting: "true" },
    "Compare the light reaching the wood and rock. Try the individual quality levels on the same frame.",
  ],
  [
    "Time of day",
    "Dawn to night",
    "path",
    { day_night_cycle: "dawn" },
    { day_night_cycle: "night" },
    "Use the same outdoor view to compare sunlight direction, ambient colour and silhouettes.",
  ],
  [
    "Weather",
    "Dry to rain",
    "town",
    { weather: "off" },
    { weather: "rain" },
    "Compare the sky, the ground and the edge of the party. Indoors, some weather effects are intentionally suppressed.",
  ],
  [
    "Surfaces",
    "Depth and texture",
    "bridge",
    { pbr_shading: "off", pbr_micro_relief: "off" },
    { pbr_shading: "strong", pbr_micro_relief: "balanced" },
    "Look at the joins in the planks and the stair edges. Texture packs can add their own material maps.",
  ],
  [
    "Focus & bloom",
    "Soft light",
    "mine",
    { depth_of_field: "off", bloom: "off" },
    { depth_of_field: "balanced", bloom: "strong" },
    "Watch the lantern glow and compare the sharpness of the near and far rock surfaces.",
  ],
  [
    "Edges",
    "Terrain and sprites",
    "bridge",
    { post_aa: "off" },
    { post_aa: "cmaa2" },
    "Compare diagonal stairs with fine sprite edges. Zoom to 4× and click the subject.",
  ],
  [
    "Screen filters",
    "Pixel grid",
    "crystal",
    { display_effect: "off" },
    { display_effect: "crt" },
    "Inspect the line spacing at the intended display size. Use a full-size PNG to judge the raster.",
  ],
  [
    "Spell motion",
    "Whelp Breath",
    "breath",
    { motion_interpolation: "off" },
    { motion_interpolation: "smooth" },
    "Look along the curve for a break. The disc shows the original spell. Combat & FX isolates the extra particles.",
  ],
  [
    "Ultrawide",
    "Anchors and HUD",
    "battle",
    { widescreen: "16_9" },
    { widescreen: "32_9" },
    "Check the party, damage number, outer scenery and menu placement. The camera width changes, so use the wipe for alignment.",
    "1600x450",
  ],
  [
    "Comfort",
    "Flash and motion",
    "breath",
    {},
    { reduced_motion: "true", flash_reduction: "true" },
    "Compare the brightest frame. A still cannot establish comfort through an entire sequence.",
  ],
  [
    "Legacy panels",
    "Text and portraits",
    "names",
    { widescreen: "off" },
    { widescreen: "32_9" },
    "Check the frame, wood grain and text. Switch scenes to inspect the title, dialogue, party and shop panels.",
    "1600x450",
  ],
  [
    "Versions",
    "Identical settings",
    "mine",
    {},
    {},
    "Choose a reference executable with --before or load two captures in Files. Hold the settings constant to isolate a code change.",
  ],
];

function node(tag: string, name = "", content?: string): any {
  const el = document.createElement(tag);
  if (name) el.className = name;
  if (content !== undefined) el.textContent = content;
  return el;
}
function choices(el: HTMLSelectElement, pairs: Array<[string | number, string]>, selected?: string | number): HTMLSelectElement {
  el.replaceChildren(...pairs.map(([value, name]) => new Option(name, String(value))));
  if (selected !== undefined) el.value = String(selected);
  return el;
}
function pick(pairs: Array<[string | number, string]>, selected: string | number | undefined, title: string, change: (value: string) => void): HTMLSelectElement {
  const el = choices(node("select"), pairs, selected);
  el.setAttribute("aria-label", title);
  el.onchange = () => change(el.value);
  return el;
}
function field(name: string, control: HTMLElement) {
  const el = node("label", "", name);
  el.append(control);
  return el;
}
function toggle(name: string, checked: boolean, onChange: (checked: boolean) => void, disabled = false) {
  const input = node("input");
  input.type = "checkbox";
  input.checked = checked;
  input.disabled = disabled;
  input.onchange = () => onChange(input.checked);
  const el = node("label", "toggle");
  el.append(input, name);
  return el;
}
function tab(title: string, detail: string, on: boolean, activate: () => void) {
  const button = node("button", "tab");
  button.append(node("span", "", title), node("small", "", detail));
  pressed(button, on);
  button.onclick = activate;
  return button;
}
function title(section: string, name: string, intro: string) {
  text("section", section);
  text("title", name);
  text("intro", intro);
}
function fail(error: any) {
  text("error", error.message || String(error));
}
async function request(args: Record<string, any>) {
  const response = await fetch("/preview", {
    method: "POST",
    headers: { "Content-Type": "application/json", "X-Preview": token },
    body: JSON.stringify(args),
  });
  const result = await response.json();
  if (!response.ok) throw Error(result.error);
  return result;
}
function work(message: string, running = false) {
  show("work", Boolean(message));
  show("progress", running);
  text("workText", message);
}
function change() {
  revision++;
  dirty = true;
  text("stale", "Selection changed. Render both to update the images.");
}
function setValue(target: Record<string, any>, key: string, value: any) {
  // Overrides are ordered. Reapplying a preset must also supersede earlier individual edits.
  delete target[key];
  target[key] = value;
}
function update(i: number, overrides: Record<string, any>) {
  for (const [k, v] of Object.entries(overrides)) {
    const target = specs.get(k).replay ? selection[i].values : selection[i].local;
    setValue(target, k, v);
  }
  change();
  resolve();
}
function resetStudy(index: number) {
  study = index;
  const [, , name, a, b] = studies[index];
  const initial = index === 1 ? {} : base;
  selection = [a, b].map((p, i) => ({
    values: overrides({ ...initial, ...p }),
    before: study === studies.length - 1 && i === 0 && data.before,
    local: {},
    vanilla: false,
    mods: {},
  }));
  $("sceneSource").value = name.includes("/") ? name.split("/")[0] : "story";
  $("stageSearch").value = "";
  sceneOptions(name);
  $("offset").value = 0;
  $("clip").checked = [6, 11, 13].includes(index);
  $("size").value = studies[index][6] || data.sizes[0];
  sequenceLimit();
  change();
  refreshLibrary();
  resolve();
}
function input(spec: any, value: any, name: string, onChange: (v: any) => void, disabled: boolean) {
  let el: any;
  if (spec.choices?.length) {
    const options = spec.choices.slice();
    if (!options.some(([v]: [any, any]) => v === value)) options.unshift([value, value || "Default"]);
    el = pick(options, value, name, onChange);
    for (const opt of Array.from<HTMLOptionElement>(el.options)) {
      if (opt.value === "custom" && spec.id.endsWith("preset")) opt.disabled = true;
    }
  } else {
    el = node("input");
    if (spec.range) {
      el.type = "number";
      [el.min, el.max, el.step] = spec.range;
    } else {
      el.autocomplete = "off";
      el.placeholder = "Compare locally";
    }
    el.value = value;
    el.setAttribute("aria-label", name);
    el.onchange = () => {
      if (!el.checkValidity() || (spec.range && !el.value)) {
        el.value = value;
        return;
      }
      onChange(el.value);
    };
  }
  el.disabled = disabled;
  return el;
}
function setting(key: string, i: number) {
  const s = specs.get(key);
  return input(
    s,
    values[i][key],
    label(i) + " · " + s.label,
    (v: any) => update(i, { [key]: v }),
    selection[i].vanilla
  );
}
function settingRows() {
  if (!scenes() || values.length !== 2) return;
  const q = $("filter").value.trim().toLowerCase(),
    group = $("category").value;
  let changed = 0,
    count = 0;
  const rows = document.createDocumentFragment();
  for (const s of data.settings) {
    const diff = values[0][s.id] !== values[1][s.id];
    changed += Number(diff);
    if (onlyChanged && !diff) continue;
    if (group && group !== s.section.split(".")[0]) continue;
    const search = [s.label, s.id, s.key, s.group, s.help, s.section, ...s.choices.flat()];
    if (q && !search.join(" ").toLowerCase().includes(q)) continue;
    const row = node("div", diff ? "cells changed" : "cells");
    const detail = node("div", "name", s.label === s.key ? s.label.replaceAll("_", " ") : s.label);
    detail.append(
      node("div", "code", s.id + (s.restart ? " · Restart" : "") + (!s.replay ? " · Local comparison" : ""))
    );
    if (s.help && s.id !== "disc.path") detail.append(node("p", "hint", s.help));
    row.append(detail, setting(s.id, 0), setting(s.id, 1));
    rows.append(row);
    count++;
  }
  if (!count) rows.append(node("p", "empty", "No matching settings. Clear the search or change the filter."));
  $("options").replaceChildren(rows);
  text("count", count + " of " + data.settings.length + " settings");
  text("differenceCount", changed + " different settings");
  const flags = selection.map((s, i) => {
    const args = s.vanilla ? ["--vanilla"] : Object.entries(s.values).map(([k, v]) => "--set " + k + "=" + v);
    if (!s.vanilla) args.push("--internal-res " + values[i]["video.internal_res"]);
    for (const id of Object.keys(s.mods)) args.push("--mod " + id);
    return (
      label(i) +
      "  " +
      (s.before ? "Earlier build" : "Current build") +
      "\n" +
      (args.join(" ") || "Default settings")
    );
  });
  text("flags", flags.join("\n\n"));
}
async function resolve() {
  const id = ++resolved;
  const focus = document.activeElement?.getAttribute("aria-label");
  try {
    const next = await Promise.all(
      selection.map(async s => {
        const current = await request({ kind: "values", values: s.values, vanilla: s.vanilla });
        return s.vanilla ? current : { ...current, ...s.local };
      })
    );
    if (id !== resolved) return;
    values = next;
    if (!scenes()) return;
    sceneSides();
    settingRows();
    modRows();
    if (focus)
      (document.querySelector('[aria-label="' + CSS.escape(focus) + '"]') as HTMLElement | null)?.focus({ preventScroll: true });
  } catch (e) {
    if (id === resolved) fail(e);
  }
}

function sceneSides() {
  const quick = ["video.look_preset", "video.scene_preset", "video.internal_res", "video.widescreen"];
  const extra = {
    2: ["soft_shadows", "shadow_strength"],
    3: ["pbr_shading", "experimental_shadow_mode"],
    4: ["radiance_cascades", "radiance_all_lighting"],
    5: ["day_night_cycle", "weather"],
    6: ["weather", "ambient_particles"],
    7: ["pbr_shading", "pbr_micro_relief"],
    8: ["depth_of_field", "bloom"],
    9: ["post_aa", "aa_mode"],
    10: ["present_shader", "display_effect"],
    11: ["motion_interpolation", "spell_impact_fx"],
    12: ["post_aa", "status_aura_fx"],
    13: ["flash_reduction", "reduced_motion"],
  };
  if ($("route").value === "room/12" && studies[study][2] === "room/12")
    quick.push("video.radiance_cascades", "video.bloom", "video.shadow_strength");
  if ($("route").value.startsWith("fight/")) {
    quick.push("display.battle_occlusion_reveal");
    if ($("route").value === "fight/55" && specs.has("display.wide_boss_framing"))
      quick.push("video.diorama_details", "display.wide_boss_framing");
  }
  const keys =
    page === "settings"
      ? ["video.look_preset", "video.scene_preset", "gameplay.mode_preset", "audio.preset", "feedback.preset"]
      : page === "mods"
        ? ["video.look_preset", "video.scene_preset"]
        : [...quick, ...((extra as Record<number, string[]>)[study] || []).map(settingId)];
  $("sides").replaceChildren(
    ...selection.map((s, i) => {
      const card = node("div", "box stack detail");
      const head = node("div", "row between");
      head.append(node("strong", i ? "pillB" : "pillA", i ? "B · After" : "A · Before"));
      head.append(
        toggle("Vanilla launch", s.vanilla, on => {
          s.vanilla = on;
          if (on) s.mods = {};
          change();
          resolve();
        })
      );
      if (data.before)
        head.append(
          pick(
            [
              ["0", "Current build"],
              ["1", "Earlier build"],
            ],
            +s.before,
            "Build " + label(i),
            (v: any) => {
              s.before = v === "1";
              change();
              settingRows();
            }
          )
        );
      const fields = node("div", "fields");
      for (const key of keys) fields.append(field(specs.get(key).label, setting(key, i)));
      if (page === "settings") {
        for (const [name, items] of [
          ["Accessibility", data.accessibility],
          ["Local preset", data.presets],
        ]) {
          if (!items.length) continue;
          const pairs: Array<[string | number, string]> = [["", "Choose preset"], ...items.map((p: any, j: number): [number, string] => [j, p.label])];
          const control = pick(pairs, "", name + " " + label(i), v => {
            if (v) update(i, items[v].values);
          });
          control.disabled = s.vanilla;
          fields.append(field(name, control));
        }
      }
      card.append(
        head,
        fields,
        node(
          "small",
          "muted",
          s.vanilla ? "Vanilla skips all packs." : Object.keys(s.mods).join(" · ") || "No mods selected"
        )
      );
      return card;
    })
  );
}
function modRows() {
  if (page !== "mods") return;
  text(
    "modHelp",
    data.mods.length
      ? "Choose trusted packs only. A new profile or theme replaces the previous one on that side. Scripts can change the replay. Packs requiring access to game internals stay off."
      : "Start the tool with --mods-dir pointing to trusted local PK4 files or unpacked packs."
  );
  $("modRows").replaceChildren();
  for (const m of data.mods) {
    const row = node("div", "cells");
    const desc = node("div", "name", m.name);
    desc.append(
      node("div", "code", [m.id, m.version, m.category].filter(Boolean).join(" · ")),
      node("p", "hint", m.internals ? "Requires game internals consent. Preview unavailable." : m.description)
    );
    row.append(desc);
    selection.forEach((s, i) => {
      row.append(
        toggle(
          label(i) + " · Enable",
          Boolean(s.mods[m.id]),
          on => {
            if (on) {
              for (const other of data.mods) {
                if (m.slots.some((slot: any) => other.slots.includes(slot))) delete s.mods[other.id];
              }
              s.mods[m.id] = {};
            } else delete s.mods[m.id];
            change();
            modRows();
            settingRows();
            sceneSides();
          },
          s.vanilla || m.internals
        )
      );
    });
    $("modRows").append(row);
    for (const spec of m.fields) {
      const line = node("div", "cells"),
        options = selection.map(s => s.mods[m.id]);
      if (!options.some(Boolean)) continue;
      const matches = (item: any, rule: any) =>
        Object.entries(rule || {}).every(
          ([k, v]) => (item?.[k] ?? m.fields.find((f: any) => f.id === k)?.default) === v
        );
      if (!options.some(item => item && matches(item, spec.visible_when))) continue;
      const title = node("span", "muted", spec.label);
      if (spec.help) title.append(node("p", "hint", spec.help));
      line.append(title);
      options.forEach((item, i) => {
        if (item && !matches(item, spec.visible_when)) {
          line.append(node("small", "", "Hidden"));
          return;
        }
        line.append(
          input(
            spec,
            item?.[spec.id] ?? spec.default,
            m.name + " · " + label(i) + " · " + spec.label,
            v => {
              item[spec.id] = v;
              change();
              modRows();
            },
            !item || !matches(item, spec.enabled_when)
          )
        );
      });
      $("modRows").append(line);
    }
  }
}
function fxRows() {
  const group = $("fxGroup").value,
    q = $("fxQuery").value.toLowerCase().trim();
  const buttons: HTMLButtonElement[] = [];
  data.effects.forEach((d: any, i: number) => {
    if (group && group !== d.group) return;
    if (q && ![d.group, d.name, d.detail, d.event[1]].join(" ").toLowerCase().includes(q)) return;
    const sub = d.group + " · " + (d.detail || "#" + d.event[1]);
    buttons.push(tab(d.name, sub, action === i, () => chooseAction(i)));
  });
  text("libTitle", buttons.length + " studies");
  $("list").replaceChildren(...buttons);
  if (!buttons.length) $("list").append(node("p", "small", "No matches. Try another name."));
  revealSelected();
}
function revealSelected() {
  const selected = $("list").querySelector("[aria-pressed=true]");
  if (selected) {
    const parent = $("list"),
      row = selected.getBoundingClientRect(),
      bounds = parent.getBoundingClientRect();
    if (row.top < bounds.top || row.bottom > bounds.bottom)
      parent.scrollTop += row.top - bounds.top + (row.height - bounds.height) / 2;
    if (row.left < bounds.left || row.right > bounds.right)
      parent.scrollLeft += row.left - bounds.left + (row.width - bounds.width) / 2;
  }
}
function chooseAction(index: number) {
  action = index;
  casting = false;
  history.replaceState(null, "", "#effects/" + index);
  refreshLibrary();
  fxSides();
  render();
}
function fxSides() {
  const d = data.effects[action];
  const actions = [data.effects[pinned ?? action], d];
  const canCast = d.event[0] === "impact" && d.group !== "Use" && d.group !== "Unused";
  const form = d.group === "Form";
  show("moment", canCast || form);
  text("cast", form ? "Sustained aura" : "Cast");
  text("impact", form ? "Shift" : "Impact");
  if (!canCast && !form) casting = false;
  pressed($("cast"), casting);
  pressed($("impact"), !casting);
  show("unpin", pinned !== null);
  title(
    d.group + " · " + (d.detail || "Native particle pass"),
    d.name,
    "Compare particles on black at the same age. The full spell, lighting and impact waves need a scene."
  );
  $("sides").replaceChildren(
    ...actions.map((entry, i) => {
      const card = node("div", "box stack detail");
      const settings = node("div", "fields");
      const levels = entry.group === "Aura" ? statusDensity : density;
      const strength = pick(
        [
          ["0", "Off"],
          ["1", "Subtle"],
          ["2", "Balanced"],
          ["3", "Strong"],
        ],
        entry.group === "Shape" ? 2 : levels[i],
        "Density " + label(i),
        v => {
          levels[i] = Number(v);
          render();
        }
      );
      strength.disabled = entry.group === "Shape";
      const sustained = entry.group === "Aura" || (entry.group === "Form" && casting);
      const gate = toggle(
        "Changing shape",
        !sustained && motion[i],
        v => {
          motion[i] = v;
          render();
        },
        sustained
      );
      settings.append(field("Particle density", strength), gate);
      if (casting && (entry.group === "Form" || (entry.event[0] === "impact" && entry.group !== "Use"))) {
        const modes = specs.get("video.experimental_spell_aura_mode").choices;
        const activeStyle = entry.group === "Form" ? crestStyle : style;
        settings.append(
          field(
            "Spell and aura style",
            pick(
              modes.map(([, v]: [any, string], j: number): [number, string] => [j, v]),
              activeStyle[i],
              "Aura style " + label(i),
              v => {
                activeStyle[i] = Number(v);
                render();
              }
            )
          )
        );
      }
      const info = node("div", "stat");
      info.id = "info" + i;
      card.append(node("strong", i ? "pillB" : "pillA", label(i) + " · " + entry.name), settings, info);
      if (entry.detail) card.append(node("small", "", entry.detail));
      if (entry.event[0] === "impact" && entry.group !== "Unused") {
        const profile = data.profiles[entry.event[1]];
        const chips = node("div", "row");
        for (const value of [profile.start, profile.end]) {
          const chip = node("span", "swatch");
          chip.title = "#" + value.toString(16).padStart(6, "0");
          chip.style.backgroundColor = chip.title;
          chips.append(chip);
        }
        chips.append(
          node("small", "", [profile.primary, profile.secondary].join(" · ").replaceAll("_", " "))
        );
        card.append(chips);
      }
      return card;
    })
  );
}
function sceneTitle() {
  const [name, detail, route, , , intro] = studies[study];
  const id = $("route").value;
  const offset = $("offset");
  const limit = data.offsetLimits?.[id] ?? 240;
  if (Number(offset.max) !== limit) {
    offset.min = String(-limit);
    offset.max = String(limit);
    if (Math.abs(offset.valueAsNumber) > limit) offset.value = 0;
  }
  if (id === route) return title(name, detail, intro);
  if (!id) return title("Find a scene", "No matches", "Try a number or a shorter name.");
  const notes = {
    story: "Both sides use the same moment in the recorded route.",
    area: "Visit a field with a chapter party and story unlocks. Optional choices can differ from your save.",
    fight: "Start at the fight with its story lineup. Open party slots use a chapter preset.",
    room: "Both visits start in the Sanctuary Plaza and use the same doorway and party.",
  };
  title(name + " · " + detail, data.scenes[id][2], (notes as Record<string, string>)[$("sceneSource").value]);
}

function refreshLibrary() {
  show("fxGroup", effects());
  show("fxQuery", effects());
  show("copyTools", scenes());
  if (effects()) {
    fxRows();
    text(
      "tip",
      "Pin the left action, then choose another. Weapon strikes compare a plain hit against the selected element when the actions match."
    );
    return;
  }
  if (page === "compare") {
    title(
      "Local files",
      "Compare two images",
      "Load a matching pair from any build. The browser keeps both files on this device."
    );
    text("libTitle", "Image inspection");
    $("list").replaceChildren(
      node(
        "p",
        "asideText",
        "Use PNG for a pixel comparison. Choose a zoom level and click a detail to center it."
      )
    );
    text("tip", "The difference view multiplies absolute channel changes by four.");
    $("sides").replaceChildren();
    return;
  }
  if (page === "mods")
    title(
      "Pack selection",
      "Compare local mods",
      "Enable a mod below and render the scene. The native effect studies use the built-in profiles."
    );
  else if (page === "settings")
    title(
      "Configuration",
      "Compare settings",
      "Change a preset, inspect the resulting values, then adjust individual settings below."
    );
  else sceneTitle();
  text("libTitle", "Scene studies");
  text(
    "tip",
    "A study resets both sides. Use the controls and settings below to isolate individual changes."
  );
  $("list").replaceChildren(
    ...studies.map(([label, summary], i) =>
      tab(label, summary, study === i, () => {
        resetStudy(i);
        if (data.disc) render();
      })
    )
  );
  revealSelected();
}

const film = $("film"),
  ctx = film.getContext("2d", { alpha: false });
let pair: any[] = [],
  frame = 0,
  timer: any,
  focusX = 0.5,
  focusY = 0.5,
  region: any,
  lastLayer: string | number = "",
  lastMeasure = "";
const buffer = (w: number, h: number) => {
  const canvas = node("canvas");
  canvas.width = w;
  canvas.height = h;
  return canvas;
};
const raw = [buffer(1, 1), buffer(1, 1)];
function layer(part: any, i: number, w: number, h: number) {
  const dst = raw[i];
  if (dst.width !== w || dst.height !== h) {
    dst.width = w;
    dst.height = h;
  }
  const g = dst.getContext("2d", { willReadFrequently: true });
  g.fillStyle = "#000";
  g.fillRect(0, 0, w, h);
  if (frame < part.frames) {
    const { cols, w: sw, h: sh, img } = part;
    const sample = part.lead?.[frame] || img;
    const source = part.lead ? 0 : frame;
    g.drawImage(
      sample,
      (source % cols) * sw,
      Math.floor(source / cols) * sh,
      sw,
      sh,
      Math.floor((w - sw) / 2),
      Math.floor((h - sh) / 2),
      sw,
      sh
    );
  }
  return dst;
}
async function decode(item: any) {
  const load = async (src: string) => {
    const img = new Image();
    img.src = src;
    await img.decode();
    if (img.width * img.height > 20000000 || Math.max(img.width, img.height) > 8192)
      throw Error("Choose an image under 20 megapixels with no side over 8192 pixels.");
    return img;
  };
  const { image, lead, ...meta } = item;
  const img = await load(image);
  const w = img.width / item.cols,
    h = item.height || img.height;
  const frames = lead && (await Promise.all(lead.map(load)));
  if (frames?.some((f: any) => f.width !== w || f.height !== h)) throw Error("The sequence changed size.");
  return { ...meta, img, lead: frames, w, h };
}
// One common crop preserves changes to the trajectory and the particle footprint.
function fxBounds(parts: any[]) {
  const w = parts[0].w,
    h = parts[0].h;
  const g = buffer(w, h).getContext("2d", { willReadFrequently: true });
  let x0 = w,
    y0 = h,
    x1 = -1,
    y1 = -1,
    peak = 0,
    best = 0;
  parts.forEach(({ img, frames, cols }: any, i: number) => {
    for (let f = 0; f < frames; f++) {
      g.drawImage(img, (f % cols) * w, Math.floor(f / cols) * h, w, h, 0, 0, w, h);
      const pixels = g.getImageData(0, 0, w, h).data;
      let energy = 0;
      for (let j = 0; j < pixels.length; j += 4) {
        const light = pixels[j] + pixels[j + 1] + pixels[j + 2];
        if (!light) continue;
        energy += light;
        const x = (j / 4) % w,
          y = Math.floor(j / 4 / w);
        x0 = Math.min(x, x0);
        x1 = Math.max(x, x1);
        y0 = Math.min(y, y0);
        y1 = Math.max(y, y1);
      }
      if (energy > peak) {
        best = f;
        peak = energy;
      }
    }
    const s = parts[i].particles === 1 ? " particle" : " particles";
    text(
      "info" + i,
      parts[i].particles +
        s +
        " at start · " +
        parts[i].lights +
        " light request" +
        (parts[i].lights === 1 ? "" : "s") +
        " · " +
        (parts[i].wave ? "Impact wave" : "No wave")
    );
  });
  const width = Math.min(w, Math.max(136, x1 - x0 + 42, (y1 - y0 + 36) * 1.45));
  const height = Math.min(h, Math.max(width / 1.5, y1 - y0 + 36));
  return { x: (x1 + x0 + 1) / 2, y: (y1 + y0 + 1) / 2, width, height, best, peak };
}
function draw() {
  if (pair.length !== 2) return;
  const w = Math.max(...pair.map(p => p.w)),
    h = Math.max(...pair.map(p => p.h));
  const mode = $("mode").value,
    zoom = +$("zoom").value;
  const sw = Math.max(1, Math.round(region.width / zoom)),
    sh = Math.max(1, Math.round(region.height / zoom));
  const x = clamp(Math.round(focusX * w - sw / 2), 0, w - sw),
    y = clamp(Math.round(focusY * h - sh / 2), 0, h - sh);
  const parallel = mode === "pair",
    split = mode === "split";
  const scaled = effects() ? Math.max(1, Math.floor(650 / sw)) : zoom;
  const scale = Math.min(scaled, 4096 / sh, 4096 / sw, Math.sqrt(10000000 / (sw * sh)));
  const width = Math.max(1, Math.round(sw * scale)),
    height = Math.max(1, Math.round(sh * scale));
  const next = parallel ? width * 2 : width;
  if (film.width !== next) film.width = next;
  if (film.height !== height) film.height = height;
  const key = [frame, x, y, sw, sh, mode === "diff"].join();
  // Moving the divider should only composite two prepared layers, even at 4K.
  if (lastLayer !== frame || (mode === "diff" && key !== lastMeasure)) {
    pair.forEach((p, i) => layer(p, i, w, h));
    lastLayer = frame;
  }
  const [a, b] = raw;
  ctx.imageSmoothingEnabled = false;
  const copy = (src: CanvasImageSource, dx = 0) => ctx.drawImage(src, x, y, sw, sh, dx, 0, width, height);
  if (mode === "a") copy(a);
  else if (mode === "b") copy(b);
  else if (parallel) {
    copy(a);
    copy(b, width);
  } else if (split) {
    const edge = Math.round((width * Number($("divider").value)) / 100);
    copy(b);
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, edge, height);
    ctx.clip();
    copy(a);
    ctx.restore();
    if (edge > 0 && edge < width) {
      ctx.fillStyle = "#f1d89a";
      ctx.fillRect(edge, 0, Math.max(1, width / 800), height);
    }
  }
  show("name0", mode !== "b");
  show("name1", mode !== "a");
  show("divider", split);
  if (lastMeasure === key && mode !== "diff") return;
  lastMeasure = key;
  const comparable = pair[0].w === pair[1].w && pair[0].h === pair[1].h;
  const px = a.getContext("2d").getImageData(x, y, sw, sh),
    py = b.getContext("2d").getImageData(x, y, sw, sh);
  const l = px.data,
    r = py.data;
  let changed = 0,
    peak = 0;
  for (let j = 0; j < l.length; j += 4) {
    const dr = Math.abs(l[j] - r[j]),
      dg = Math.abs(l[j + 1] - r[j + 1]),
      db = Math.abs(l[j + 2] - r[j + 2]);
    if (dr || dg || db) changed++;
    peak = Math.max(peak, dr, dg, db);
    if (mode === "diff") {
      l[j] = dr * 4;
      l[j + 1] = dg * 4;
      l[j + 2] = db * 4;
    }
  }
  if (mode === "diff") {
    a.getContext("2d").putImageData(px, x, y);
    copy(a);
    lastLayer = "";
  }
  text(
    "metrics",
    !comparable
      ? "Different sizes · centered"
      : changed === 0
        ? "Identical RGB in view"
        : format.format(changed) + " px · peak " + peak + "/255" + (mode === "diff" ? " · 4× gain" : "")
  );
  $("frame").value = frame;
  const step = pair[0].step || 2;
  text(
    "frameTime",
    effects()
      ? Math.round(((1 + step * frame) * 1000) / 60) + " ms"
      : "VBlank " + format.format(pair[0].tick - step * (pair[0].frames - 1 - frame))
  );
  text("position", sw + " × " + sh + " in view");
}
function stop() {
  clearInterval(timer);
  timer = null;
  text("play", "Play");
}
function seek(n: number) {
  frame = clamp(n, 0, Number($("frame").max));
  draw();
}
const recordingType = (types: string[]) =>
  window.MediaRecorder && film.captureStream && types.find((type: string) => MediaRecorder.isTypeSupported(type));
const movieType = recordingType(["video/mp4;codecs=avc1.42E028", "video/webm;codecs=vp8", "video/webm", "video/mp4"]);
const soundType = window.AudioContext && recordingType([
  "video/mp4;codecs=avc1.42E028,mp4a.40.2", "video/webm;codecs=vp8,opus", "video/webm", "video/mp4",
]);
const frameDelay = () => (1000 / (scenes() ? 59.81733 : 60)) * (pair[0].step || 2) * +$("speed").value;
function download(url: string, suffix: string) {
  const link = node("a");
  link.download = "comparison." + suffix;
  link.href = url;
  link.click();
}
// A blocked audio context or stalled encoder must not leave the controls locked.
async function recordingReady(task: Promise<any>, message: string) {
  let timer;
  try {
    await Promise.race([task, new Promise((_, reject) => {
      timer = setTimeout(() => reject(Error(message)), 3000);
    })]);
  } finally {
    clearTimeout(timer);
  }
}
// The browser owns both imported images and the video. Only the displayed crop is recorded.
async function saveMovie() {
  if (!pair.length || !$("work").hidden || $("workspace").inert) return;
  stop();
  const active = rendering, saved = frame, divider = $("divider").value;
  const count = Number($("frame").max) + 1;
  const sweep = count === 1 && $("mode").value === "split";
  const delay = count === 1 ? 1000 / 30 : frameDelay();
  const samples = count * Math.ceil(2600 / (count * delay));
  const scale = Math.min(1, 1920 / film.width, 1080 / film.height);
  const even = (n: number) => Math.max(2, 2 * Math.round(n * scale / 2));
  const output = buffer(even(film.width), even(film.height));
  const paint = output.getContext("2d", { alpha: false });
  const stream = output.captureStream(30);
  const sound = scenes() && $("sound").checked && pair[$("mode").value === "a" ? 0 : 1].sound;
  const mimeType = sound ? soundType : movieType;
  let audio, source;
  $("workspace").inert = true;
  try {
    if (sound) {
      // Only a private game mix enters this stream. No microphone, speaker or desktop capture.
      audio = new AudioContext({ sinkId: { type: "none" } } as AudioContextOptions);
      await recordingReady(audio.resume(), "The browser blocked audio. Click Save video or turn off effects audio.");
      const bus = audio.createMediaStreamDestination();
      source = audio.createBufferSource();
      source.buffer = await audio.decodeAudioData(Uint8Array.from(atob(sound), c => c.charCodeAt(0)).buffer);
      source.loop = true;
      source.playbackRate.value = source.buffer.duration * 1000 / (count * delay);
      source.connect(bus);
      stream.addTrack(bus.stream.getAudioTracks()[0]);
    }
    const recorder = new MediaRecorder(stream, { mimeType, videoBitsPerSecond: 6000000 });
    const chunks: Blob[] = [];
    let failure;
    recorder.ondataavailable = e => { if (e.data.size) chunks.push(e.data); };
    recorder.onerror = e => { failure = e.error || Error("The browser could not record this clip."); };
    const done = new Promise(resolve => { recorder.onstop = resolve; });
    text("error", "");
    recorder.start();
    source?.start();
    const start = performance.now();
    for (let i = 0; i < samples; i++) {
      if (failure) throw failure;
      if (active !== rendering) return;
      if (document.hidden) throw Error("Keep the preview tab visible while saving a clip.");
      text("movie", "Saving " + Math.round(100 * i / samples) + "%");
      if (sweep) $("divider").value = clamp(130 - 160 * i / (samples - 1), 0, 100);
      if (sweep || count > 1) seek(i % count);
      paint.drawImage(film, 0, 0, output.width, output.height);
      const remaining = start + (i + 1) * delay - performance.now();
      await new Promise(resolve => setTimeout(resolve, Math.max(12, remaining)));
    }
    recorder.stop();
    await recordingReady(done, "The browser could not finish this clip.");
    if (failure) throw failure;
    if (!chunks.length) throw Error("The recording was empty. Try another browser.");
    const url = URL.createObjectURL(new Blob(chunks, { type: mimeType }));
    download(url, mimeType.startsWith("video/mp4") ? "mp4" : "webm");
    setTimeout(() => URL.revokeObjectURL(url), 30000);
  } finally {
    stream.getTracks().forEach((track: MediaStreamTrack) => track.stop());
    if (audio) audio.close().catch(fail);
    $("workspace").inert = false;
    text("movie", "Save video");
    if (active === rendering) {
      $("divider").value = divider;
      seek(saved);
    }
  }
}
function home() {
  if (!pair.length) return;
  focusX = region.x / Math.max(...pair.map(p => p.w));
  focusY = region.y / Math.max(...pair.map(p => p.h));
  draw();
}
function present(results: any[], names: string[]) {
  const [a, b] = results,
    w = Math.max(a.w, b.w),
    h = Math.max(a.h, b.h);
  if (w * h > 20000000) throw Error("Choose two images that fit in a common 20 megapixel frame.");
  pair = results.slice();
  lastLayer = lastMeasure = "";
  show("stamp", true);
  show("transport", effects() || Math.max(a.frames, b.frames) > 1);
  text("name0", "A · " + names[0]);
  text("name1", "B · " + names[1]);
  region = effects() ? fxBounds(pair) : { x: w / 2, y: h / 2, width: w, height: h, best: 0 };
  frame = scenes() ? a.frames - 1 : region.best;
  $("frame").max = Math.max(1, a.frames, b.frames) - 1;
  $("play").disabled = Number($("frame").max) === 0;
  $("zoom").value = 1;
  $("divider").value = 50;
  home();
  work("");
  let note = "";
  if (effects() && !region.peak)
    note =
      "No visible particle layer in this sample. A cue may only request light, sound, vibration or a wave.";
  if (scenes()) {
    const scale = pair
      .map((v: any, i: number) => label(i) + " " + (v.scale ? v.scale + "×" : "unknown scale"))
      .join(" / ");
    text(
      "guide",
      (a.frames > 1 ? "Ends at VBlank " : "VBlank ") +
        format.format(a.tick) +
        " · " +
        b.adapter +
        " · " +
        scale +
        (b.lineup ? " · " + b.lineup : " · Shift-click to center, then zoom.")
    );
    if (a.area !== b.area)
      note =
        "Different overlays at this time. The route may have diverged. A loaded " +
        a.area +
        " and B loaded " +
        b.area +
        ".";
    if (a.lineup && a.lineup !== b.lineup) note += " A used " + a.lineup + ".";
    if (a.adapter !== b.adapter) note += " The two builds used different adapters.";
    if (a.frames > 1 && data.privateAudio && $("sound").checked && soundType) {
      const tracks = pair.flatMap((p: any, i: number) => p.sound ? [label(i)] : []);
      note += tracks.length ? " Export audio available on " + tracks.join(" and ") + "." : " Silent clip.";
    }
    if (selection.some((v: any) => v.before) && pair.some((v: any) => v.viewport === "auto"))
      note +=
        " Older headless builds use 4∶3 for Auto. Choose a fixed viewport to compare the same aspect ratio.";
  }
  text("stale", note);
  dirty = false;
}
function renderArgs(i: number) {
  if (effects()) {
    const index = i === 0 ? (pinned ?? action) : action;
    const d = data.effects[index];
    const sustain = casting && d.group === "Form";
    const cast = casting && d.event[0] === "impact" && d.group !== "Use";
    const level = d.group === "Aura" ? statusDensity[i] : density[i];
    return {
      kind: "effect",
      index,
      density: d.group === "Shape" ? 2 : level,
      motion: d.group !== "Aura" && !sustain && motion[i],
      cast,
      sustain,
      style: cast ? style[i] : sustain ? crestStyle[i] : 0,
      plain: !i && pinned === null && d.group === "Strike",
    };
  }
  const { before, values, vanilla, mods } = selection[i];
  return {
    kind: "scene",
    before,
    values,
    vanilla,
    mods,
    scene: $("route").value,
    size: $("size").value,
    offset: Number($("offset").value),
    clip: $("clip").checked,
    sound: $("clip").checked && $("sound").checked && data.privateAudio && !!soundType,
  };
}
async function render() {
  stop();
  const id = ++rendering,
    at = revision;
  text("stale", "");
  text("error", "");
  if (scenes() && !$("route").value) {
    work("Choose a scene that matches your search.");
    return;
  }
  if (scenes() && (!$("offset").checkValidity() || !$("offset").value)) {
    $("offset").reportValidity();
    return;
  }
  if (scenes() && !data.disc) {
    work(
      "Start with --disc for game scenes. Combat & FX, settings and file comparisons work without a disc."
    );
    return;
  }
  if (effects() && [pinned ?? action, action].some(i => data.effects[i].group === "Unused")) {
    pair = [];
    work("This is an unused ability slot. The game has no named effect for it.");
    return;
  }
  const requests = [renderArgs(0), renderArgs(1)];
  const names = requests.map((r, i) => {
    if (effects()) {
      const study = data.effects[r.index];
      const tag =
        r.density === 0
          ? "Off"
          : r.plain
            ? "Plain hit"
            : r.sustain
              ? r.style >= 2
                ? "Ribbons"
                : "Motes"
              : study.group === "Aura"
                ? ["Off", "Subtle", "Balanced", "Strong"][r.density ?? 0]
                : r.motion
                  ? "Animated"
                  : "Fixed";
      return tag + " · " + study.name;
    }
    const keys = Object.keys(r.values).filter(k => r.values[k] !== requests[1 - i].values[k]);
    const key = keys.at(-1) || "video.scene_preset",
      opt = specs.get(key);
    const value = opt.choices.find((c: any) => c[0] === r.values[key])?.[1] || r.values[key] || "Default";
    const note = Object.keys(r.mods).join(", ");
    return (
      (r.before ? "Earlier build · " : "") +
      (r.vanilla ? "Vanilla launch" : note || (opt.range ? opt.label + " " + value : value))
    );
  });
  const rendered = [];
  try {
    for (const [i, args] of requests.entries()) {
      if (id !== rendering) return;
      const title = effects() ? names[i] : data.scenes[args.scene][2];
      const staged = !effects() && (args.scene.includes("/") || data.scenes[args.scene][0].startsWith("h3-"));
      const warmup = staged && !i ? " · First visit prepares a temporary camp save." : "";
      work("Rendering " + label(i) + " of A / B · " + title + warmup, true);
      const item = await request(args);
      if (id !== rendering) return;
      rendered.push(await decode(item));
    }
    if (id !== rendering) return;
    if (at !== revision) {
      work("Settings changed during capture. Render again to update the pair.");
      return;
    }
    present(rendered, names);
  } catch (e) {
    if (id === rendering) {
      work("No new comparison was produced.");
      fail(e);
    }
  }
}

// Milliseconds from the same frozen scenes on each adapter. Only the cascade draws are timed.
const intervals = [
  [6794, 9.61, 7.798, 0.394, 0.382],
  [8594, 5.044, 4.006, 0.377, 0.365],
  [10994, 2.892, 2.588, 0.281, 0.269],
  [11500, 5.842, 4.83, 0.334, 0.325],
  [12679, 1.979, 1.819, 0.095, 0.094],
  [14693, 3.353, 2.874, 0.334, 0.324],
];
function benchRow([name, a, b]: [string, any, any], max: number) {
  const row = node("div", "barrow"),
    bars = node("div", "bars");
  const unit = node("div", "stat");
  [a, b].forEach((v, i) => {
    const bar = node("i");
    bar.style.setProperty("--width", (100 * (v ?? 0)) / max + "%");
    bars.append(bar);
    unit.append(
      node("span", i ? "pillB" : "pillA", label(i) + " " + (v === null ? "No data" : format.format(v)))
    );
  });
  bars.append(unit);
  const delta = a > 0 && b !== null ? (((b - a) / a) * 100).toFixed(1) + "%" : "N/A";
  row.append(node("span", "", name), bars, node("output", "delta", delta));
  return row;
}
function chart() {
  const type = $("dataset").value;
  show("metric", type === "custom");
  let rows, method, note, key;
  if (type === "custom") {
    const metric = $("metric").value;
    key = summaries.map(d => d?.name);
    const names = new Set<string>(summaries.flatMap((d: any) => d?.items.map((r: any) => String(r.scenario)) ?? []));
    rows = Array.from(names, name => [
      name,
      ...[0, 1].map(i => {
        const item = summaries[i]?.items.find((d: any) => name === d.scenario);
        return item?.aggregate[metric]?.median ?? null;
      }),
    ]);
    method = "Compare two summary.json files from tools/bench.py. Only matching scenario names share a row.";
    note =
      "Values are medians in the selected metric’s own units. Check the build, adapter, route and settings before comparing.";
  } else if (type === "cost") {
    key = ["Mine", "Whelp Breath"];
    method =
      "Recorded GPU post passes in milliseconds on the two-compute-unit AMD integrated GPU. 1280 × 800, 16∶10. Compare resolution and cascade quality.";
    rows = [
      ["2× Low", 9.2, 8.98],
      ["2× Medium", 10.22, 9.39],
      ["2× High", 14.1, 11.85],
      ["3× Medium", 17.22, 16.9],
      ["3× High", 20.81, 19.35],
    ];
    note =
      "The 60 Hz budget for a complete frame is 16.67 ms. These measurements cover post effects only. A Steam Deck timing requires testing that device.";
  } else {
    const idx = type === "amd" ? 1 : 3;
    key = ["Original", "Grouped reads"];
    rows = intervals.map(t => ["VBlank " + format.format(t[0]), t[idx], t[idx + 1]]);
    method =
      "Recorded Radiance Cascades time in milliseconds. Vulkan, 960 × 540, 2×, Modern HD, Diorama, CMAA2, Smooth, High. Same adapter on both sides.";
    note =
      "Dauna, before and after the grouped fetch change. Six warmups and 19 timed presentations per shader and scene. A averages the reference medians on either side of B. Percentages use the displayed times.";
  }
  text("method", method);
  text("note", note + " Delta is relative to A. These values do not measure this browser.");
  $("benchmarkKey").replaceChildren(
    ...[0, 1].map(i =>
      node("span", "badge " + (i ? "pillB" : "pillA"), label(i) + " · " + (key[i] || "Choose a file"))
    )
  );
  const max = Math.max(0.001, ...rows.flatMap(r => r.slice(1)));
  $("graph").replaceChildren(...rows.map((r: any) => benchRow(r as [string, any, any], max)));
  if (!rows.length) $("graph").append(node("p", "empty", "Choose a benchmark file to begin."));
}
async function loadBench(file: File | undefined, i: number) {
  if (!file) return;
  text("error", "");
  if (file.size > 32 * 1024 * 1024) throw Error("Choose a summary smaller than 32 MiB.");
  const rows = JSON.parse(await file.text());
  if (!Array.isArray(rows) || rows.length > 1000) throw Error("Expected a bench.py summary.");
  const items = rows.filter(r => !r.skipped && !r.exit_code && typeof r.scenario === "string" && r.aggregate);
  const series = new Set<string>();
  for (const sample of [...items, ...(summaries[1 - i]?.items || [])]) {
    for (const [name, raw] of Object.entries(sample.aggregate)) {
      const v = raw as { median?: number } | null;
      if (!Number.isFinite(v?.median) || (v?.median ?? -1) < 0) throw Error("Expected finite nonnegative medians.");
      series.add(name);
    }
  }
  if (!items.length || !series.size) throw Error("No successful benchmark samples.");
  summaries[i] = { name: file.name, items };
  $("dataset").value = "custom";
  const metric = $("metric").value || "frame_p50_ms";
  choices(
    $("metric"),
    Array.from(series, m => [m, m]),
    series.has(metric) ? metric : undefined
  );
  chart();
}
async function loadFile(file: File | undefined, i: number) {
  if (!file) return;
  text("error", "");
  if (!["image/png", "image/webp", "image/jpeg"].includes(file.type) || file.size > 32 * 1024 * 1024)
    throw Error("Choose a PNG, JPEG or WebP under 32 MiB.");
  const url = URL.createObjectURL(file);
  try {
    imports[i] = await decode({ image: url, frames: 1, cols: 1, name: file.name });
  } finally {
    URL.revokeObjectURL(url);
  }
  if (page === "compare") files();
}
function files() {
  if (imports[0] && imports[1])
    present(
      imports,
      imports.map(d => d.name)
    );
  else
    work("Choose " + (imports[0] ? "image B" : imports[1] ? "image A" : "two screenshots") + " to compare.");
}

function anchorStudy() {
  const pos = Number($("point").value);
  text("percent", pos + "%");
  const formats = ["4∶3", "16∶10", "16∶9", "21∶9", "32∶9", "4∶1 Auto"];
  $("tracks").replaceChildren(
    ...data.anchors.map(({ width, points }: any, i: number) => {
      const [guest, norm] = points[pos];
      const x = Math.round(norm * width);
      const old = clamp(x, 0.04 * width, 0.96 * width);
      const dropped = guest <= -64 || guest >= 384;
      const row = node("div"),
        head = node("div", "row between");
      const baseline = dropped ? "A dropped" : "A " + Number(old.toFixed(2));
      head.append(
        node("strong", "", formats[i] + " · " + width + " columns"),
        node("span", "stat", "Game X " + guest + " · " + baseline + " · B " + x)
      );
      const track = node("div", "track"),
        center = node("span");
      center.style.width = (320 / width) * 100 + "%";
      track.append(center);
      for (const v of dropped ? [x] : [old, x]) {
        const mark = node("i");
        mark.style.left = (100 * v) / width + "%";
        track.append(mark);
      }
      row.append(head, track);
      return row;
    })
  );
}

let playSelection = false;
function navigate() {
  const [chapter, index] = location.hash.slice(1).split("/");
  const pages = ["scenes", "effects", "mods", "settings", "compare", "timings", "anchors"];
  const previous = page;
  page = pages.includes(chapter) ? chapter : data.disc ? "scenes" : "effects";
  stop();
  rendering++;
  $("gain").value = "1";
  film.style.filter = "";
  text("error", "");
  text("stale", "");
  for (const a of Array.from(document.querySelectorAll<HTMLAnchorElement>("nav a"))) {
    if (a.hash === "#" + page) a.setAttribute("aria-current", "page");
    else a.removeAttribute("aria-current");
  }
  show("bench", page === "timings");
  show("anchors", page === "anchors");
  show("workspace", page !== "timings" && page !== "anchors" && !setup());
  $(setup() ? "aboveSettings" : "underScene").append($("pairSettings"));
  show("aboveSettings", setup());
  show("returnScene", setup());
  text("returnScene", data.disc ? "Render and compare" : "Back to scenes");
  show("sceneBar", scenes());
  show("settingPanel", scenes() && page !== "mods");
  show("packs", page === "mods");
  show("fxBar", effects());
  show("transport", effects());
  show("fileBar", page === "compare");
  if (page === "anchors") {
    title(
      "Impact placement",
      "Ultrawide anchors",
      "Drag the slider to compare the same point across display widths. Try the first and last 4% of each view."
    );
    anchorStudy();
    return;
  }
  if (page === "timings") {
    title(
      "GPU measurements",
      "Frame cost",
      "Read the timing scope under each chart. A negative delta means the selected value fell."
    );
    chart();
    return;
  }
  const reuse = scenes() && ["scenes", "settings", "mods"].includes(previous) && pair.length === 2;
  if (!reuse) {
    pair = [];
    ctx.clearRect(0, 0, film.width, film.height);
    text("metrics", "");
    text("position", "");
    $("mode").value = effects() ? "pair" : "split";
    work("");
  }
  if (!reuse) text("guide", "In Wipe, drag to compare. Shift-click a detail to center zoom.");
  show("stamp", reuse);
  if (reuse) show("transport", pair[0].frames > 1);
  if (effects() && data.effects[Number(index)]) action = Number(index);
  if (effects() && index !== undefined) casting = false;
  refreshLibrary();
  if (setup()) {
    resolve();
  } else if (effects()) {
    fxSides();
    render();
  } else if (scenes()) {
    resolve();
    if (data.disc && (playSelection || (!reuse && !selection.some(s => Object.keys(s.mods).length))))
      render();
    else if (!reuse)
      work(
        data.disc
          ? "Render both sides to apply the selected packs."
          : "Start with --disc to capture the game. Compare settings below."
      );
    else if (dirty) change();
  } else files();
  playSelection = false;
  window.scrollTo(0, 0);
}

function pointer(e: PointerEvent) {
  const r = film.getBoundingClientRect();
  const scale = Math.min(r.width / film.width, r.height / film.height);
  const x = (e.clientX - r.left - r.width / 2) / scale / film.width + 0.5;
  const y = (e.clientY - r.top - r.height / 2) / scale / film.height + 0.5;
  return { x: clamp(x, 0, 1), y: clamp(y, 0, 1) };
}
function sequenceLimit() {
  const [w, h] = $("size").value.split("x").map(Number);
  $("clip").disabled = w * h > 1920 * 1080;
  if ($("clip").disabled) $("clip").checked = false;
  show("soundOption", $("clip").checked && data.privateAudio && !!soundType);
  $("clip").parentElement.title = $("clip").disabled
    ? "Use 1080p or smaller for a sequence."
    : "A short sequence ending on the selected frame";
}

function stagePosition() {
  if (page === "scenes") {
    sceneTitle();
    if (values?.length) sceneSides();
  }
  const { selectedIndex, length } = $("route");
  $("replay").disabled = !data.disc || selectedIndex < 0;
  $("stageBack").disabled = selectedIndex <= 0;
  $("stageNext").disabled = selectedIndex + 1 >= length;
  text("stageCount", length ? selectedIndex + 1 + " / " + length : "No match");
}

function sceneOptions(selected?: string | number) {
  const source = $("sceneSource").value;
  const query = $("stageSearch").value.trim().toLowerCase();
  const matches = Object.entries(data.scenes)
    .filter(([id]) => source === "story" ? !id.includes("/") : id.startsWith(source + "/"))
    .filter(([id, entry]) => {
      if (!query) return true;
      if (/^[0-9]+$/.test(query)) return Number(id.split("/")[1]) === Number(query);
      return (entry as any)[2].toLowerCase().includes(query);
    });
  choices($("route"), matches.map(([id, entry]): [string, string] => [id, (entry as any)[2]]), selected);
  show("stageTools", source !== "story");
  stagePosition();
}

function bind() {
  $("status").textContent = data.disc ? "Disc connected" : "Local only";
  show("sceneSet", data.survey);
  sceneOptions();
  $("sceneSource").onchange = () => {
    $("stageSearch").value = "";
    $("offset").value = 0;
    sceneOptions();
    change();
  };
  $("stageSearch").oninput = () => {
    sceneOptions();
    change();
  };
  for (const [id, step] of [["stageBack", -1], ["stageNext", 1]] as Array<[string, number]>) {
    $(id).onclick = () => {
      $("route").selectedIndex += step;
      stagePosition();
      change();
    };
  }
  $("route").onchange = () => {
    stagePosition();
    change();
  };
  choices(
    $("size"),
    data.sizes.map((v: string): [string, string] => [v, v.replace("x", " × ")])
  );
  $("point").oninput = anchorStudy;
  $("wideStudy").onclick = () => resetStudy(12);
  for (const id of ["offset", "sound"]) $(id).onchange = change;
  $("clip").onchange = $("size").onchange = () => {
    sequenceLimit();
    change();
  };
  const groups = new Set<string>(data.settings.map((s: any) => String(s.section.split(".")[0])));
  choices($("category"), [["", "All sections"], ...Array.from(groups, (s): [string, string] => [s, s])]);
  $("category").onchange = settingRows;
  $("filter").oninput = settingRows;
  $("changed").onclick = () => {
    onlyChanged = !onlyChanged;
    pressed($("changed"), onlyChanged);
    settingRows();
  };
  text(
    "scope",
    "Values come from the current engine’s clean configuration before mods and hardware limits. Local comparisons stay in this page. The disc replay keeps speakers silent and skips interactive feedback polling. HDR output here is an SDR capture."
  );
  $("clone").onclick = () => {
    selection[1] = structuredClone(selection[0]);
    change();
    resolve();
  };
  $("swap").onclick = () => {
    selection.reverse();
    change();
    resolve();
  };
  $("reset").onclick = () => resetStudy(study);
  $("returnScene").onclick = () => {
    playSelection = true;
    location.hash = "scenes";
  };
  $("replay").onclick = render;
  $("renderFx").onclick = render;
  const fxGroups: string[] = Array.from(new Set<string>(data.effects.map((d: any) => String(d.group)))).sort();
  choices($("fxGroup"), [
    ["", "All types"],
    ...fxGroups.map((g): [string, string] => [g, g + " · " + data.effects.filter((d: any) => d.group === g).length]),
  ]);
  $("fxGroup").onchange = fxRows;
  $("fxQuery").oninput = fxRows;
  $("pin").onclick = () => {
    pinned = action;
    fxSides();
    render();
  };
  $("unpin").onclick = () => {
    pinned = null;
    fxSides();
    render();
  };
  for (const id of ["impact", "cast"])
    $(id).onclick = () => {
      casting = id === "cast";
      fxSides();
      render();
    };
  $("gain").onchange = () => {
    film.style.filter = "brightness(" + $("gain").value + ")";
  };
  $("mode").onchange = draw;
  $("divider").oninput = draw;
  $("center").onclick = home;
  $("zoom").onchange = draw;
  $("save").onclick = () => {
    if (!pair.length || !$("work").hidden) return;
    download(film.toDataURL(), "png");
  };
  if (movieType) $("movie").onclick = () => saveMovie().catch(fail);
  else {
    $("movie").disabled = true;
    $("movie").title = "This browser cannot record a canvas. Try a current desktop browser.";
  }
  film.onpointerdown = (e: PointerEvent) => {
    if (!e.isPrimary || !pair.length || e.button !== 0) return;
    const { x, y } = pointer(e);
    if ($("mode").value === "split" && !e.shiftKey) {
      film.setPointerCapture(e.pointerId);
      $("divider").value = x * 100;
    } else {
      const w = Math.max(...pair.map(p => p.w)),
        h = Math.max(...pair.map(p => p.h));
      const sw = region.width / +$("zoom").value,
        sh = region.height / +$("zoom").value;
      const xx = $("mode").value === "pair" ? (x * 2) % 1 : x;
      focusX = (clamp(w * focusX - sw / 2, 0, w - sw) + xx * sw) / w;
      focusY = (clamp(h * focusY - sh / 2, 0, h - sh) + y * sh) / h;
    }
    draw();
  };
  film.onpointermove = (e: PointerEvent) => {
    if (film.hasPointerCapture(e.pointerId)) {
      $("divider").value = pointer(e).x * 100;
      draw();
    }
  };
  $("play").onclick = () => {
    if (timer) {
      stop();
      return;
    }
    if (!pair.length || !$("work").hidden) return;
    seek(0);
    text("play", "Pause");
    timer = setInterval(
      () => {
        seek(frame + 1);
        if (frame >= Number($("frame").max)) stop();
      },
      frameDelay()
    );
  };
  $("frame").oninput = (e: Event) => {
    stop();
    seek(Number((e.target as HTMLInputElement).value));
  };
  $("prev").onclick = () => {
    stop();
    seek(frame - 1);
  };
  $("next").onclick = () => {
    stop();
    seek(frame + 1);
  };
  $("speed").onchange = stop;
  $("dataset").onchange = chart;
  $("metric").onchange = chart;
  for (const i of [0, 1]) {
    $("file" + i).onchange = (e: any) => loadFile(e.target.files[0], i).catch(fail);
    $("bench" + i).onchange = (e: any) => loadBench(e.target.files[0], i).catch(fail);
  }
  new ResizeObserver(revealSelected).observe($("list"));
  window.addEventListener("hashchange", navigate);
}

async function start() {
  const result = await fetch("/catalog", { headers: { "X-Preview": token } });
  data = await result.json();
  if (!result.ok) throw Error(data.error);
  specs = new Map(data.settings.map((s: any) => [s.id, s]));
  if (data.survey) {
    // The last study always compares builds with identical settings.
    studies.splice(studies.length - 1, 0,
      [
        "Hall of Fire",
        "Party and platforms",
        "fight/18",
        { scene_preset: "vanilla" },
        {},
        "Compare the riders with the platforms below them. Step through the next two fights to see the party and opponent change.",
      ],
      [
        "Battle visibility",
        "Through scenery",
        "fight/27",
        { "display.battle_occlusion_reveal": "off" },
        { "display.battle_occlusion_reveal": "soft_window" },
        "Look for the railing in front of the party. Try each reveal style and check that unobstructed sprites keep their colors.",
      ],
      [
        "Dark Lab",
        "Light on steel",
        "room/12",
        { scene_preset: "vanilla" },
        {},
        "Compare the blue rails and the party on the grating. Check that the lit edges stay distinct from the dark steel.",
      ],
      [
        "Field framing",
        "Extra room at the sides",
        "area/23",
        { widescreen: "off" },
        {},
        "Compare the original field with the wider view. Change the output size to check other screens.",
        "1600x450",
      ]
    );
    if (specs.has("display.wide_boss_framing"))
      studies.splice(studies.length - 1, 0, [
        "Final battle",
        "Wide boss framing",
        "fight/55",
        { "display.wide_boss_framing": "false" },
        { "display.wide_boss_framing": "true" },
        "Story spoilers. The wide view shifts the stage and interface together. Compare the horns and the party at their original size.",
        "1600x450",
      ]);
  }
  action = data.effects.findIndex((d: any) => d.event[0] === "impact" && d.event[1] === 120);
  if (action < 0) action = 0;
  bind();
  resetStudy(0);
  navigate();
}
start().catch(fail);
