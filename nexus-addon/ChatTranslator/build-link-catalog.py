"""Build the DLL's bilingual game-link snapshot from the public GW2 API."""

import base64
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct
import time
from urllib.error import HTTPError, URLError
from urllib.request import urlopen


API = "https://api.guildwars2.com/v2/"
LANGUAGES = ("en", "zh")
RESOURCES = {2: "items", 6: "skills", 7: "traits", 10: "skins", 11: "outfits", 14: "achievements"}
OUTPUT = Path(__file__).with_name("link-catalog.bin")
MAX_CATALOG_BYTES = 64 * 1024 * 1024


def write_catalog(data):
    if not 8 <= len(data) <= MAX_CATALOG_BYTES or not data.startswith(b"CTL1"):
        raise ValueError("Invalid uncompressed link catalog")

    cabinet = ctypes.WinDLL("cabinet", use_last_error=True)
    pointer, size = ctypes.c_void_p, ctypes.c_size_t
    cabinet.CreateCompressor.argtypes = (wintypes.DWORD, pointer, ctypes.POINTER(pointer))
    cabinet.CreateCompressor.restype = wintypes.BOOL
    cabinet.Compress.argtypes = (pointer, ctypes.c_char_p, size, pointer, size, ctypes.POINTER(size))
    cabinet.Compress.restype = wintypes.BOOL
    cabinet.CloseCompressor.argtypes = (pointer,)
    cabinet.CloseCompressor.restype = wintypes.BOOL

    compressor = pointer()
    if not cabinet.CreateCompressor(2, None, ctypes.byref(compressor)):  # COMPRESS_ALGORITHM_MSZIP
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        written = size()
        if not cabinet.Compress(compressor, data, len(data), None, 0, ctypes.byref(written)):
            error = ctypes.get_last_error()
            if error != 122:  # ERROR_INSUFFICIENT_BUFFER
                raise ctypes.WinError(error)
        compressed = ctypes.create_string_buffer(written.value)
        if not cabinet.Compress(compressor, data, len(data), compressed, len(compressed), ctypes.byref(written)):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        cabinet.CloseCompressor(compressor)

    temporary = OUTPUT.with_suffix(".tmp")
    temporary.write_bytes(struct.pack("<4sI", b"CTZ1", len(data)) + compressed[:written.value])
    temporary.replace(OUTPUT)
    print(f"{len(data):,} bytes compressed to {OUTPUT.stat().st_size:,} bytes", flush=True)


def fetch(path):
    for attempt in range(5):
        try:
            with urlopen(API + path, timeout=35) as response:
                return json.load(response)
        except HTTPError as error:
            if error.code == 404 and "/floors/" in path:
                return None
            if error.code not in (429, 500, 502, 503, 504) or attempt == 4:
                raise
            delay = error.headers.get("Retry-After", "")
            time.sleep(int(delay) if delay.isdecimal() else 2 ** (attempt + 1))
        except (URLError, TimeoutError):
            if attempt == 4:
                raise
            time.sleep(2 ** (attempt + 1))


def clean(value, limit):
    return str(value or "").replace("\0", "").strip().encode("utf-8")[:limit].decode("utf-8", "ignore")


def details(kind, record, language):
    description = record.get("description")
    if kind == 2:
        item = record.get("details") or {}
        heading = " · ".join(filter(None, (record.get("rarity"), item.get("type") or record.get("type"))))
        labels = ("Required level", "Defense", "Minimum weapon strength", "Maximum weapon strength") if language == "en" else (
            "需求等级", "防御", "武器威力下限", "武器威力上限")
        values = (record.get("level"), item.get("defense"), item.get("min_power"), item.get("max_power"))
        stats = [f"{label}: {value}" for label, value in zip(labels, values) if type(value) is int and value > 0]
        description = description or item.get("description")
        return "\n\n".join(filter(None, ("\n".join(filter(None, [heading, *stats])), description)))
    lines = [description] if description else []
    fields = {"Recharge": ("value", " s"), "Time": ("duration", " s"), "Distance": ("distance", ""),
              "Percent": ("value", "%"), "Number": ("value", ""), "Buff": ("duration", " s")}
    for fact in record.get("facts", []):
        fact_type = fact.get("type")
        if fact_type not in fields:
            continue
        field, suffix = fields[fact_type]
        label = fact.get("status" if fact_type == "Buff" else "text")
        value = fact.get(field)
        if not label or type(value) not in (int, float):
            continue
        line = label if fact_type == "Buff" and not value else f"{label}: {value:g}{suffix}"
        if fact_type == "Buff" and fact.get("description"):
            line += " — " + fact["description"]
        lines.append(line)
    if kind == 14:
        lines.extend(record[key] for key in ("requirement", "locked_text") if record.get(key))
    return "\n".join(lines)


def build():
    entries = {}

    def put(kind, id_, language, name, description):
        name = clean(name, 512)
        if name and name.strip("?") and 0 < id_ <= 0xffffffff:
            entry = entries.setdefault((kind, id_), ["", "", "", ""])
            offset = LANGUAGES.index(language) * 2
            if not entry[offset]:
                entry[offset:offset + 2] = [name, clean(description, 3072)]

    with ThreadPoolExecutor(6) as pool:
        for kind, resource in RESOURCES.items():
            ids = sorted(set(fetch(resource)))
            batches = [",".join(map(str, ids[start:start + 200])) for start in range(0, len(ids), 200)]
            for language in LANGUAGES:
                urls = [f"{resource}?ids={batch}&lang={language}" for batch in batches]
                for records in pool.map(fetch, urls):
                    for record in records:
                        put(kind, record["id"], language, record.get("name"), details(kind, record, language))
                print(f"{resource} {language}: {len(ids)} listed IDs", flush=True)

        floors = []
        for continent in fetch("continents"):
            floor_ids = fetch(f"continents/{continent}")["floors"]
            floors.extend(f"continents/{continent}/floors/{floor}" for floor in [1, *sorted(set(floor_ids) - {1})])
        for language in LANGUAGES:
            for floor in pool.map(fetch, (f"{path}?lang={language}" for path in floors)):
                if floor is None:
                    continue
                for region in (floor.get("regions") or {}).values():
                    for game_map in (region.get("maps") or {}).values():
                        for point in (game_map.get("points_of_interest") or {}).values():
                            put(4, point["id"], language, point.get("name"), game_map.get("name"))
            for objective in fetch(f"wvw/objectives?ids=all&lang={language}"):
                code = base64.b64decode(objective["chat_link"][2:-1])
                if len(code) == 9 and code[0] == 12:
                    # The link stores objective ID first and map ID second.
                    objective_id, map_id = struct.unpack_from("<II", code, 1)
                    if 0 < objective_id <= 0xffff and 0 < map_id <= 0xffff:
                        put(12, (map_id << 16) | objective_id, language, objective.get("name"), objective.get("type"))
            print(f"map links {language}: processed {len(floors)} floor endpoints", flush=True)

    offsets = {}
    strings = bytearray()
    index = bytearray()
    for (kind, id_), fields in sorted(entries.items()):
        payload = "\0".join(fields).encode("utf-8") + b"\0"
        offset = offsets.get(payload)
        if offset is None:
            offset = len(strings)
            offsets[payload] = offset
            strings.extend(payload)
        index.extend(struct.pack("<IIII", kind, id_, offset, len(payload)))
    output = b"CTL1" + struct.pack("<I", len(entries)) + index + strings
    write_catalog(output)
    print(f"Entries by link type: {dict(sorted(Counter(kind for kind, _ in entries).items()))}")


if __name__ == "__main__":
    build()
