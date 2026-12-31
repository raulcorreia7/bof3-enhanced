"""Read story progress in a BOF3SNAP captured after loading a generated memory card."""

from __future__ import annotations

import re
import struct
from pathlib import Path


def resident_state(snapshot: bytes, frames: int) -> bytes:
    # console/snapshot.h: version 1, 32-byte header, followed by typed chunks.
    if len(snapshot) < 32 or snapshot[:8] != b"BOF3SNAP":
        raise ValueError("missing snapshot header")
    version, frame, chunks = struct.unpack_from("<I4xQI", snapshot, 8)
    if version != 1 or frame < frames:
        raise ValueError(f"unexpected snapshot version {version} or early frame {frame}")
    offset = 32
    resident = None
    for _ in range(chunks):
        tag, size, version = struct.unpack_from("<4sII", snapshot, offset)
        offset += 12
        if tag == b"RBSS":
            if version != 1 or resident is not None:
                raise ValueError("unsupported or duplicate resident chunk")
            resident = snapshot[offset : offset + size]
        offset += size
    if offset != len(snapshot) or resident is None:
        raise ValueError("invalid snapshot length or missing resident chunk")
    return resident


def live_save(resident: bytes, card: bytes, slot_num: int = 1) -> bytes:
    # PS1 memory card blocks are 0x2000 bytes; block 0 is directory, slot N starts at N * 0x2000.
    # menu/save_data.h: scenario snapshot and slot summary stay unchanged on load.
    if slot_num < 1 or slot_num > 15:
        raise ValueError(f"invalid memory-card slot {slot_num}")
    base = (slot_num * 0x2000) + 0x200
    slot = card[base : base + 0x10B0]
    if len(slot) != 0x10B0 or not any(slot[0xCA0:0xCBC]):
        raise ValueError(f"missing slot-{slot_num} summary")
    matches = []
    for match in re.finditer(re.escape(slot[0xCA0:0xCBC]), resident):
        start = match.start() - 0xCA0
        if start < 0:
            continue
        data = resident[start : start + len(slot)]
        # SAVE_RunLoadVerify clears the live checksum. Reject cached card copies.
        if len(data) == len(slot) and data[:16] == slot[:16] and data[0x70:0x72] == b"\0\0":
            matches.append(data)
    if len(matches) != 1:
        raise ValueError(f"expected one live save matching slot {slot_num}, found {len(matches)}")
    return matches[0]


def _check_flag_bits(data: bytes, expected: dict) -> list[str]:
    errors = []
    flag_row = int(expected.get("flag_row", 1))
    flags = data[0x5B0 + (8 * flag_row)]
    if "flags" in expected and flags != int(expected["flags"]):
        errors.append(
            f"scenario {flag_row} flags: expected {int(expected['flags']):#04x}, saw {flags:#04x}"
        )
    if "flags_mask" in expected:
        mask = int(expected["flags_mask"])
        if (flags & mask) != mask:
            errors.append(
                f"scenario {flag_row} flags mask: expected {mask:#04x} set, saw {flags:#04x}"
            )
    for bit in expected.get("event_flags_set", ()):
        b = int(bit)
        if (data[0x650 + (b >> 3)] & (1 << (b & 7))) == 0:
            errors.append(f"event flag {b}: expected set, saw clear")
    for bit in expected.get("event_flags_clear", ()):
        b = int(bit)
        if (data[0x650 + (b >> 3)] & (1 << (b & 7))) != 0:
            errors.append(f"event flag {b}: expected clear, saw set")
    return errors


def _check_party_and_items(data: bytes, expected: dict) -> list[str]:
    errors = []
    if "genes_mask" in expected:
        genes = struct.unpack_from("<I", data, 0xC70)[0]
        wanted_genes = int(expected["genes_mask"])
        if (genes & wanted_genes) != wanted_genes:
            errors.append(f"genes mask: expected {wanted_genes:#x}, saw {genes:#x}")
    if "party" in expected:
        wanted_party = [int(x) for x in expected["party"]]
        actual_party = list(data[0x682 : 0x682 + len(wanted_party)])
        if actual_party != wanted_party:
            errors.append(f"party: expected {wanted_party}, saw {actual_party}")
    for item, wanted in expected.get("items", {}).items():
        count = sum(data[0x974 + i] for i in range(128) if data[0x774 + i] == int(item))
        if count != wanted:
            errors.append(f"item {item}: expected {wanted}, saw {count}")
    return errors


def problems(snapshot: Path, card: Path | None, frames: int, expected: dict | None) -> list[str]:
    if expected is None:
        return []
    slot_num = int(expected.get("slot", 1))
    if card is None:
        return [f"story checkpoint requires a slot-{slot_num} memory card"]
    try:
        data = live_save(
            resident_state(snapshot.read_bytes(), frames), card.read_bytes(), slot_num=slot_num
        )
    except (OSError, ValueError, struct.error) as error:
        return [f"story checkpoint: {error}"]
    errors = []
    if "scenario" in expected and data[0x000] != int(expected["scenario"]):
        errors.append(f"scenario: expected {int(expected['scenario'])}, saw {data[0x000]}")
    if "area" in expected and data[0x024] != int(expected["area"]):
        errors.append(f"area: expected {int(expected['area'])}, saw {data[0x024]}")
    errors.extend(_check_flag_bits(data, expected))
    errors.extend(_check_party_and_items(data, expected))
    return errors


def ordered_gate_problems(
    report: dict,
    gates: list[dict] | None,
    forbid_images: list[str] | tuple[str, ...] = (),
) -> list[str]:
    """Validate strictly ordered monotonic playthrough gates and forbidden images."""
    errors: list[str] = []
    image_events = report.get("image_events")
    if not isinstance(image_events, list) or not image_events:
        image_events = report.get("images", [])
    scene_events = report.get("scene_events", [])

    if forbid_images:
        forbidden = set(forbid_images)
        for ev in image_events:
            img = str(ev.get("image", ""))
            if img in forbidden:
                errors.append(f"forbidden image {img} loaded at VBlank {ev.get('vblank', '?')}")
                break

    if not gates:
        return errors

    cursor_vb = -1
    last_ok = "start"
    for idx, gate in enumerate(gates):
        label = str(gate.get("name", f"gate[{idx}]"))
        min_vb = max(cursor_vb + 1, gate.get("min_vblank", 0))
        max_vb = gate.get("max_vblank")
        source = image_events if "image" in gate else scene_events
        fields = {k: v for k, v in gate.items() if k not in ("name", "min_vblank", "max_vblank")}
        matched_vb = next(
            (
                ev["vblank"]
                for ev in source
                if ev.get("vblank", -1) >= min_vb
                and fields
                and all(ev.get(key) == value for key, value in fields.items())
            ),
            None,
        )
        if matched_vb is None:
            errors.append(
                f"ordered gate '{label}' not reached after '{last_ok}' (cursor VBlank {cursor_vb})"
            )
            break
        if max_vb is not None and matched_vb > max_vb:
            errors.append(
                f"ordered gate '{label}' reached late at VBlank {matched_vb} (max {max_vb})"
            )
            break
        cursor_vb = matched_vb
        last_ok = f"{label}@{matched_vb}"
    return errors
