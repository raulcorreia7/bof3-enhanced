"""Read story progress in a BOF3SNAP captured after loading a generated slot-one card."""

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


def live_save(resident: bytes, card: bytes) -> bytes:
    # The generated card has one file in block 1 after the directory and icon.
    # menu/save_data.h: scenario snapshot and slot summary stay unchanged on load.
    # Match both to find the native SaveData regardless of host pointer sizes.
    slot = card[0x2200:0x32B0]
    if len(slot) != 0x10B0 or not any(slot[0xCA0:0xCBC]):
        raise ValueError("missing slot-one summary")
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
        raise ValueError(f"expected one live save matching slot one, found {len(matches)}")
    return matches[0]


def problems(snapshot: Path, card: Path | None, frames: int, expected: dict | None) -> list[str]:
    if expected is None:
        return []
    if card is None:
        return ["story checkpoint requires a slot-one memory card"]
    try:
        data = live_save(resident_state(snapshot.read_bytes(), frames), card.read_bytes())
    except (OSError, ValueError, struct.error) as error:
        return [f"story checkpoint: {error}"]
    errors = []
    flags = data[0x5B8]  # scene_flag_rows[1][0]
    if flags != expected["flags"]:
        errors.append(f"scenario 1 flags: expected {expected['flags']:#04x}, saw {flags:#04x}")
    for item, wanted in expected.get("items", {}).items():
        count = sum(data[0x974 + i] for i in range(128) if data[0x774 + i] == int(item))
        if count != wanted:
            errors.append(f"item {item}: expected {wanted}, saw {count}")
    return errors
