#!/usr/bin/env python3
"""Validate project-owned Markdown links and heading anchors offline."""
from __future__ import annotations

import re
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]
CORE_FILES = (
    "README.md",
    "CONTRIBUTING.md",
    "SECURITY.md",
    "CHANGELOG.md",
    "components/wolfssl/README.md",
)
FENCE_RE = re.compile(r"^\s*(```|~~~)")
HEADING_RE = re.compile(r"^(#{1,6})\s+(.+?)\s*#*\s*$")
LINK_RE = re.compile(r"(?<!!)\[[^\]]*\]\(([^)\n]+)\)")
SKIP_PREFIXES = ("http://", "https://", "mailto:", "tel:")


def slugify(text: str) -> str:
    text = re.sub(r"<[^>]+>", "", text).strip().lower()
    text = re.sub(r"[^\w\- ]", "", text, flags=re.UNICODE)
    return text.replace(" ", "-")


def document_headings(path: Path) -> set[str]:
    headings: set[str] = set()
    in_fence = False
    for line in path.read_text(encoding="utf-8").splitlines():
        if FENCE_RE.match(line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        match = HEADING_RE.match(line)
        if match:
            headings.add(slugify(match.group(2)))
    return headings


def destination(raw: str) -> str:
    value = raw.strip()
    if value.startswith("<") and ">" in value:
        return value[1:value.index(">")]
    return value.split()[0] if value.split() else ""


def project_documents() -> list[Path]:
    docs = [ROOT / name for name in CORE_FILES]
    docs.extend(sorted((ROOT / "docs").glob("*.md")))
    return [path.resolve() for path in docs]


def validate(documents: list[Path] | None = None) -> list[str]:
    docs = documents or project_documents()
    heading_cache: dict[Path, set[str]] = {}
    errors: list[str] = []
    for doc in docs:
        text = doc.read_text(encoding="utf-8")
        in_fence = False
        for line_number, line in enumerate(text.splitlines(), 1):
            if FENCE_RE.match(line):
                in_fence = not in_fence
                continue
            if in_fence:
                continue
            for match in LINK_RE.finditer(line):
                raw = match.group(1).strip()
                target = destination(raw)
                if not target or target.startswith(SKIP_PREFIXES):
                    continue
                target = unquote(target)
                rel_path, _, fragment = target.partition("#")
                linked = (doc.parent / rel_path).resolve() if rel_path else doc.resolve()
                try:
                    linked.relative_to(ROOT)
                except ValueError:
                    errors.append(f"{doc.relative_to(ROOT)}:{line_number}: link escapes repository: {target}")
                    continue
                if rel_path and not linked.exists():
                    errors.append(f"{doc.relative_to(ROOT)}:{line_number}: missing target: {target}")
                    continue
                if fragment and linked.suffix.lower() == ".md":
                    if linked not in heading_cache:
                        heading_cache[linked] = document_headings(linked)
                    if fragment not in heading_cache[linked]:
                        errors.append(f"{doc.relative_to(ROOT)}:{line_number}: missing anchor: {target}")
    return errors


def main() -> int:
    docs = project_documents()
    errors = validate(docs)
    if errors:
        for error in errors:
            print(f"ERROR: {error}")
        print(f"Documentation check failed with {len(errors)} error(s).")
        return 1
    print(f"Documentation check passed: {len(docs)} files, all local links and anchors resolve.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
