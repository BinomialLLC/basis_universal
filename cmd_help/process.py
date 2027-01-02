#!/usr/bin/env python3
"""Generate CLI help headers from cmd_help/*.txt (single source of truth).

Usage:
    python cmd_help/process.py                 # Regenerate all tool help headers
    python cmd_help/process.py --check         # Verify all tool help headers are in sync
    python cmd_help/process.py --tool pack     # Regenerate only basisu_pack_tool_help.h
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys

MAX_CHUNK_BYTES = 4000
MAX_SHORT_LINE_LEN = 80
TOPIC_NAME_RE = re.compile(r"^[a-z0-9_]+$")
RESERVED_TOPICS = {"all", "full"}


@dataclass(frozen=True)
class HelpTarget:
    name: str
    input_name: str
    output_name: str
    symbol_prefix: str


TARGETS: tuple[HelpTarget, ...] = (
    HelpTarget("basisu", "cmd_help.txt", "basisu_tool_help.h", "g_basisu_help"),
    HelpTarget("pack", "pack_help.txt", "basisu_pack_tool_help.h", "g_basisu_pack_help"),
    HelpTarget("unpack", "unpack_help.txt", "basisu_unpack_tool_help.h", "g_basisu_unpack_help"),
    HelpTarget("image", "image_help.txt", "basisu_image_tool_help.h", "g_basisu_image_help"),
)


def escape_c_line(line: str) -> str:
    """Escape a single line (without trailing newline) for a C string literal."""
    out = []
    q_run = 0
    for ch in line:
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
            q_run = 0
        elif ch == '"':
            out.append('\\"')
            q_run = 0
        elif ch == "\t":
            out.append("\\t")
            q_run = 0
        elif ch == "\r":
            raise ValueError("Unexpected CR character in line")
        elif code < 0x20 or code == 0x7F:
            raise ValueError(f"Unexpected control character 0x{code:02X} in line")
        elif ch == "?":
            if q_run >= 1:
                out.append("\\?")
            else:
                out.append("?")
            q_run += 1
        else:
            out.append(ch)
            q_run = 0
    return "".join(out)


def trim_blank_edges(lines: list[str]) -> list[str]:
    start = 0
    end = len(lines)
    while start < end and lines[start] == "":
        start += 1
    while end > start and lines[end - 1] == "":
        end -= 1
    return lines[start:end]


def split_chunks(lines: list[str], section_name: str) -> list[list[str]]:
    """Split lines into chunks of <= MAX_CHUNK_BYTES UTF-8 bytes on newline boundaries."""
    chunks: list[list[str]] = []
    cur: list[str] = []
    cur_bytes = 0

    for line in lines:
        line_bytes = len(line.encode("utf-8")) + 1  # +1 for '\n'
        if line_bytes > MAX_CHUNK_BYTES:
            raise ValueError(
                f"Section '{section_name}' has a single line exceeding {MAX_CHUNK_BYTES} UTF-8 bytes ({line_bytes} bytes)"
            )
        if cur and (cur_bytes + line_bytes > MAX_CHUNK_BYTES):
            chunks.append(cur)
            cur = [line]
            cur_bytes = line_bytes
        else:
            cur.append(line)
            cur_bytes += line_bytes

    if cur:
        chunks.append(cur)

    for idx, ch in enumerate(chunks):
        raw_bytes = len(("\n".join(ch) + "\n").encode("utf-8"))
        if raw_bytes == 0 or raw_bytes > MAX_CHUNK_BYTES:
            raise ValueError(
                f"Section '{section_name}' chunk {idx} byte length out of range: {raw_bytes}"
            )

    return chunks


def parse_help_source(text: str) -> tuple[list[str], list[dict]]:
    """Parse a cmd_help/*.txt source into (short_lines, topics) with strict fail-closed validation."""
    raw_lines = text.split("\n")
    if raw_lines and raw_lines[-1] == "":
        raw_lines.pop()

    short_lines: list[str] | None = None
    in_short = False
    cur_short: list[str] = []

    topics: list[dict] = []
    cur_topic: dict | None = None
    seen_names: set[str] = set()

    for lineno, line in enumerate(raw_lines, start=1):
        if "\r" in line:
            raise ValueError(f"Line {lineno}: stray carriage return")

        if line.startswith("@@"):
            if line != line.rstrip():
                raise ValueError(f"Line {lineno}: trailing whitespace on directive")

            if line == "@@SHORT_BEGIN":
                if in_short:
                    raise ValueError(f"Line {lineno}: nested @@SHORT_BEGIN")
                if short_lines is not None:
                    raise ValueError(f"Line {lineno}: duplicate @@SHORT_BEGIN")
                if cur_topic is not None:
                    raise ValueError(f"Line {lineno}: @@SHORT_BEGIN must precede @@TOPIC blocks")
                in_short = True
                cur_short = []
                continue

            if line == "@@SHORT_END":
                if not in_short:
                    raise ValueError(f"Line {lineno}: @@SHORT_END without @@SHORT_BEGIN")
                in_short = False
                short_lines = trim_blank_edges(cur_short)
                if not short_lines:
                    raise ValueError(f"Line {lineno}: @@SHORT block is empty")
                continue

            if line.startswith("@@TOPIC "):
                if in_short:
                    raise ValueError(f"Line {lineno}: @@TOPIC inside @@SHORT block (missing @@SHORT_END)")
                spec = line[len("@@TOPIC "):]
                parts = [p.strip() for p in spec.split("|")]
                if len(parts) not in (2, 3):
                    raise ValueError(
                        f"Line {lineno}: @@TOPIC must be '@@TOPIC <name> | <summary> [| <aliases>]'"
                    )
                name = parts[0]
                summary = parts[1]
                aliases_raw = parts[2] if len(parts) == 3 else ""

                if not TOPIC_NAME_RE.match(name):
                    raise ValueError(f"Line {lineno}: invalid topic name '{name}' (must match ^[a-z0-9_]+$)")
                if name in RESERVED_TOPICS:
                    raise ValueError(f"Line {lineno}: topic name '{name}' is reserved")
                if name in seen_names:
                    raise ValueError(f"Line {lineno}: duplicate topic/alias name '{name}'")
                if not summary:
                    raise ValueError(f"Line {lineno}: empty summary for topic '{name}'")

                formatted_index_line = f"  {name:<10} {summary}"
                if len(formatted_index_line) > MAX_SHORT_LINE_LEN:
                    raise ValueError(
                        f"Line {lineno}: topic index line for '{name}' exceeds {MAX_SHORT_LINE_LEN} chars "
                        f"({len(formatted_index_line)}): {formatted_index_line!r}"
                    )

                seen_names.add(name)

                aliases: list[str] = []
                if aliases_raw:
                    for raw_alias in aliases_raw.split(","):
                        alias = raw_alias.strip()
                        if not alias:
                            raise ValueError(f"Line {lineno}: empty alias in topic '{name}'")
                        if not TOPIC_NAME_RE.match(alias):
                            raise ValueError(
                                f"Line {lineno}: invalid alias '{alias}' in topic '{name}' (must match ^[a-z0-9_]+$)"
                            )
                        if alias in RESERVED_TOPICS:
                            raise ValueError(f"Line {lineno}: alias '{alias}' in topic '{name}' is reserved")
                        if alias in seen_names:
                            raise ValueError(f"Line {lineno}: alias '{alias}' collides with an existing topic or alias")
                        seen_names.add(alias)
                        aliases.append(alias)

                cur_topic = {
                    "name": name,
                    "summary": summary,
                    "aliases": aliases,
                    "lines": [],
                    "lineno": lineno,
                }
                topics.append(cur_topic)
                continue

            raise ValueError(f"Line {lineno}: unknown directive '{line}'")

        # Content or blank line
        if line != line.rstrip():
            raise ValueError(f"Line {lineno}: trailing whitespace")

        if in_short:
            expanded_len = len(line.expandtabs(8))
            if expanded_len > MAX_SHORT_LINE_LEN:
                raise ValueError(
                    f"Line {lineno}: @@SHORT line exceeds {MAX_SHORT_LINE_LEN} chars ({expanded_len}): {line!r}"
                )
            cur_short.append(line)
        elif cur_topic is not None:
            expanded_len = len(line.expandtabs(8))
            if expanded_len > MAX_SHORT_LINE_LEN and "http://" not in line and "https://" not in line:
                raise ValueError(
                    f"Line {lineno}: topic '{cur_topic['name']}' line exceeds {MAX_SHORT_LINE_LEN} chars "
                    f"({expanded_len}): {line!r}"
                )
            cur_topic["lines"].append(line)
        else:
            if line != "":
                raise ValueError(f"Line {lineno}: unowned text outside @@SHORT or @@TOPIC: {line!r}")

    if in_short:
        raise ValueError("Unclosed @@SHORT_BEGIN (missing @@SHORT_END)")
    if short_lines is None:
        raise ValueError("Missing @@SHORT_BEGIN / @@SHORT_END block")
    if not topics:
        raise ValueError("No @@TOPIC blocks found")

    for topic in topics:
        topic["lines"] = trim_blank_edges(topic["lines"])
        if not topic["lines"]:
            raise ValueError(f"Line {topic['lineno']}: topic '{topic['name']}' has an empty body")

    return short_lines, topics


def emit_chunk_array(var_name: str, chunks: list[list[str]]) -> list[str]:
    out = [f"static const char* const {var_name}[] =", "{"]
    for chunk in chunks:
        for i, line in enumerate(chunk):
            escaped = escape_c_line(line)
            suffix = "," if i == len(chunk) - 1 else ""
            out.append(f'\t"{escaped}\\n"{suffix}')
    out.append("\tnullptr")
    out.append("};")
    return out


def generate_header(short_lines: list[str], topics: list[dict], target: HelpTarget) -> tuple[str, int]:
    """Generate a single-TU tool help header and return (header_text, max_chunk_bytes).

    Note: Each generated header defines `struct basisu_help_topic` and static globals
    for single-TU inclusion by its corresponding CLI tool executable.
    """
    max_chunk_bytes = 0

    def track_max(chunks: list[list[str]]) -> None:
        nonlocal max_chunk_bytes
        for ch in chunks:
            b = len(("\n".join(ch) + "\n").encode("utf-8"))
            if b > max_chunk_bytes:
                max_chunk_bytes = b

    short_chunks = split_chunks(short_lines, "short")
    track_max(short_chunks)

    topic_chunks_list: list[list[list[str]]] = []
    for topic in topics:
        chunks = split_chunks(topic["lines"], topic["name"])
        track_max(chunks)
        topic_chunks_list.append(chunks)

    prefix = target.symbol_prefix

    out: list[str] = [
        f"// Auto-generated from cmd_help/{target.input_name} by cmd_help/process.py -- DO NOT EDIT DIRECTLY.",
        "#pragma once",
        "",
        "#include <cstddef>",
        "",
        "struct basisu_help_topic",
        "{",
        "\tconst char* m_name;",
        "\tconst char* m_summary;",
        "\tconst char* m_aliases;",
        "\tconst char* const* m_chunks;",
        "};",
        "",
    ]

    out.extend(emit_chunk_array(f"{prefix}_short_chunks", short_chunks))
    out.append("")

    for topic, chunks in zip(topics, topic_chunks_list):
        var_name = f"{prefix}_topic_{topic['name']}_chunks"
        out.extend(emit_chunk_array(var_name, chunks))
        out.append("")

    out.append(f"static const basisu_help_topic {prefix}_topics[] =")
    out.append("{")
    for topic in topics:
        name = escape_c_line(topic["name"])
        summary = escape_c_line(topic["summary"])
        aliases = escape_c_line(",".join(topic["aliases"]))
        var_name = f"{prefix}_topic_{topic['name']}_chunks"
        out.append(f'\t{{ "{name}", "{summary}", "{aliases}", {var_name} }},')
    out.append("};")
    out.append("")
    out.append(
        f"static const std::size_t {prefix}_topic_count = sizeof({prefix}_topics) / sizeof({prefix}_topics[0]);"
    )
    out.append("")

    return "\n".join(out), max_chunk_bytes


def process_target(script_dir: Path, target: HelpTarget, check: bool) -> int:
    input_path = script_dir / target.input_name
    output_path = script_dir.parent / target.output_name

    if not input_path.is_file():
        print(f"ERROR: missing input file: {input_path}", file=sys.stderr)
        return 1

    try:
        source_text = input_path.read_bytes().decode("utf-8")
        short_lines, topics = parse_help_source(source_text)
        header_text, max_chunk_bytes = generate_header(short_lines, topics, target)
    except ValueError as exc:
        print(f"ERROR ({target.input_name}): {exc}", file=sys.stderr)
        return 1

    if check:
        if not output_path.is_file():
            print(f"ERROR: missing generated header: {output_path}", file=sys.stderr)
            return 1
        existing_bytes = output_path.read_bytes()
        expected_bytes = header_text.encode("utf-8")
        if existing_bytes != expected_bytes:
            print(
                f"ERROR: {output_path} is out of date with {input_path}. "
                f"Run 'python cmd_help/process.py' to regenerate.",
                file=sys.stderr,
            )
            return 1
        print(
            f"OK: {output_path.name} is in sync "
            f"({len(short_lines)} short lines, {len(topics)} topics, max chunk {max_chunk_bytes} bytes)."
        )
        return 0

    with open(output_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(header_text)

    print(
        f"Generated {output_path.name}: {len(short_lines)} short lines, "
        f"{len(topics)} topics, max chunk {max_chunk_bytes} bytes."
    )
    return 0


def main() -> int:
    tool_choices = ["all"] + [t.name for t in TARGETS]
    parser = argparse.ArgumentParser(
        description="Generate or verify CLI help headers from cmd_help/*.txt."
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify generated help headers match their cmd_help/*.txt sources without modifying files.",
    )
    parser.add_argument(
        "--tool",
        choices=tool_choices,
        default="all",
        help="Select which tool help target to process (default: all).",
    )
    args = parser.parse_args()

    script_dir = Path(__file__).resolve().parent
    selected = TARGETS if args.tool == "all" else tuple(t for t in TARGETS if t.name == args.tool)

    exit_code = 0
    for target in selected:
        if process_target(script_dir, target, args.check) != 0:
            exit_code = 1
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
