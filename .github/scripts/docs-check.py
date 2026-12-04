#!/usr/bin/env python3
"""Documentation checks (AGENTS.md, "Documents are a single source of truth"). Standard library only.

Checks, over the files tracked by git (staged files count as tracked):
  links      every relative Markdown link resolves to a file or folder, and every #anchor to a heading (GitHub
             slugs); folders in LINK_SKIP_DIRS are left out
  wikilinks  every Obsidian [[wikilink]] and ![[embed]] in the vault resolves to a note or file, and every
             [[note#Heading]] to a heading of that note
  canvas     every file card of a tracked .canvas board points to a file of the vault
  thai       no Thai characters outside the allow-list below (English for all code and documents)
  adrindex   docs-obsidian/adr/README.md links every ADR of docs-obsidian/adr/
  expindex   docs-obsidian/experiments/README.md links every experiment folder of docs-obsidian/experiments/

The checks do not judge whether a document is true; see AGENTS.md, "Check on every edit of a document".

Usage: .github/scripts/docs-check.py [--repo DIR]. Exit status 1 when anything fails; every problem is printed
as path:line: message.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import unicodedata
from urllib.parse import unquote

VAULT = "docs-obsidian"
ADR_DIR = f"{VAULT}/adr"
ADR_INDEX = f"{ADR_DIR}/README.md"
EXP_DIR = f"{VAULT}/experiments"
EXP_INDEX = f"{EXP_DIR}/README.md"

# --- Thai allow-list -------------------------------------------------------------------------------------------------
THAI = re.compile("[\u0e00-\u0e7f]")
# Characters of the Thai block that are not Thai text.
THAI_ALLOWED_CHARS = {"\u0e3f"}  # baht sign, in prices
# Files that still hold Thai text from before the English-only rule. Remove a file from this list when it is
# translated; AGENTS.md treats the translation as a task of its own.
THAI_ALLOWED_FILES = {
    "docs-obsidian/hardware/lis2dh12.md": "LIS2DH12 notes written in Thai before the English-only rule",
    "myprojects/monitor-application/ESP32-power-monitor/web/index.html": "UI text partly translated to English",
}

# Folders whose Markdown links are not checked: copies of third-party samples, kept as they came.
LINK_SKIP_DIRS = {
    "samples/": "Circuit Dojo nRF9160 Feather samples; their images were not copied into this repo",
}

LINK_RE = re.compile(r"!?\[(?:[^\]\\]|\\.)*\]\(\s*<?([^)\s>]+)>?(?:\s+\"[^\"]*\")?\s*\)")
WIKI_RE = re.compile(r"!?\[\[([^\]\n]+?)\]\]")
HEADING_RE = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
HTML_ANCHOR_RE = re.compile(r"<a\s+(?:[^>]*?\s)?(?:id|name)=\"([^\"]+)\"", re.I)
FENCE_RE = re.compile(r"^\s*(```|~~~)")
INLINE_CODE_RE = re.compile(r"(`+)(.+?)\1")
SCHEME_RE = re.compile(r"^[a-z][a-z0-9+.-]*:", re.I)
ADR_FILE_RE = re.compile(rf"^{re.escape(ADR_DIR)}/(\d{{4}}-[^/]+)\.md$")
EXP_DIR_RE = re.compile(rf"^{re.escape(EXP_DIR)}/(\d{{4}}-[^/]+)/")


def tracked_files(repo):
    out = subprocess.run(["git", "-C", repo, "ls-files", "-z"], check=True, capture_output=True).stdout
    return sorted(p for p in out.decode().split("\0") if p and os.path.isfile(os.path.join(repo, p)))


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except (UnicodeDecodeError, OSError):
        return None


def slug(text):
    """GitHub's heading anchor: rendered text, lower case, punctuation removed, spaces to hyphens."""
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)  # links -> their text
    text = re.sub(r"<[^>]+>", "", text)                    # inline HTML
    text = text.strip().lower()
    kept = [ch for ch in text if ch in " -_" or ch.isalnum() or unicodedata.category(ch).startswith("M")]
    return "".join(kept).replace(" ", "-")


def wiki_heading_key(text):
    """Obsidian matches [[note#Heading]] on the heading text; compare it without case, links and punctuation."""
    text = re.sub(r"\[\[(?:[^\]|]*\|)?([^\]]*)\]\]", r"\1", text)
    return slug(text).replace("-", "")


def strip_front_matter(text):
    if text.startswith("---\n"):
        end = text.find("\n---", 4)
        if end != -1:
            return "\n" * text.count("\n", 0, end + 4) + text[end + 4:]
    return text


def markdown_lines(text, strip_code=True):
    """Yields (line number, line) outside fenced code blocks and YAML front matter, by default without inline code."""
    fenced = False
    for n, line in enumerate(strip_front_matter(text).splitlines(), 1):
        if FENCE_RE.match(line):
            fenced = not fenced
            continue
        if not fenced:
            yield n, INLINE_CODE_RE.sub("", line) if strip_code else line


def headings_of(text):
    """(GitHub anchors, Obsidian heading keys) of a Markdown text."""
    seen, anchors, keys = {}, set(), set()
    for _, line in markdown_lines(text, strip_code=False):
        m = HEADING_RE.match(line)
        if m:
            base = slug(m.group(2))
            k = seen.get(base, 0)
            seen[base] = k + 1
            anchors.add(base if k == 0 else f"{base}-{k}")
            keys.add(wiki_heading_key(m.group(2)))
        anchors.update(HTML_ANCHOR_RE.findall(line))
    return anchors, keys


class Repo:
    def __init__(self, root, files):
        self.root = root
        self.files = files
        self.dirs = {os.path.dirname(p) for p in files}
        for d in list(self.dirs):
            while d:
                d = os.path.dirname(d)
                self.dirs.add(d)
        self.vault_by_name = {}
        for p in files:
            if p.startswith(VAULT + "/"):
                self.vault_by_name.setdefault(os.path.basename(p).lower(), []).append(p)
        self._headings = {}

    def exists(self, path):
        return path in self.dirs or os.path.exists(os.path.join(self.root, path))

    def headings(self, path):
        if path not in self._headings:
            self._headings[path] = headings_of(read_text(os.path.join(self.root, path)) or "")
        return self._headings[path]

    def resolve_wiki(self, source, target):
        """Obsidian's lookup: a path from the vault root, a path from the note's folder, or a unique file name."""
        name = target if os.path.splitext(target)[1] else target + ".md"
        candidates = [os.path.normpath(os.path.join(VAULT, name)),
                      os.path.normpath(os.path.join(os.path.dirname(source), name))]
        for c in candidates:
            if c in self.files or c in self.dirs:
                return c
        if "/" in name:
            matches = [p for p in self.vault_by_name.get(os.path.basename(name).lower(), [])
                       if p.lower().endswith("/" + name.lower())]
        else:
            matches = self.vault_by_name.get(name.lower(), [])
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            return ("ambiguous", matches)
        return None


def check_links(repo, problems):
    md = [p for p in repo.files if p.endswith(".md") and not p.startswith(tuple(LINK_SKIP_DIRS))]
    for path in md:
        text = read_text(os.path.join(repo.root, path))
        if text is None:
            continue
        for n, line in markdown_lines(text):
            for m in LINK_RE.finditer(line):
                target = m.group(1)
                if SCHEME_RE.match(target):  # http:, https:, mailto:, ...
                    continue
                file_part, _, anchor = target.partition("#")
                file_part = unquote(file_part)
                if file_part:
                    resolved = os.path.normpath(os.path.join(os.path.dirname(path), file_part))
                    if resolved.startswith(".."):
                        problems.append(f"{path}:{n}: link leaves the repo: {target}")
                        continue
                    if not repo.exists(resolved):
                        problems.append(f"{path}:{n}: broken link: {target}")
                        continue
                else:
                    resolved = path
                if anchor and resolved.endswith(".md") and anchor not in repo.headings(resolved)[0]:
                    problems.append(f"{path}:{n}: missing anchor #{anchor} in {resolved}")
    return len(md)


def wiki_targets(text):
    for n, line in markdown_lines(text):
        for m in WIKI_RE.finditer(line):
            inner = m.group(1).replace("\\|", "|")
            target = inner.split("|", 1)[0].strip()
            yield n, target


def check_wikilinks(repo, problems):
    notes = [p for p in repo.files if p.startswith(VAULT + "/") and p.endswith(".md")]
    for path in notes:
        text = read_text(os.path.join(repo.root, path))
        if text is None:
            continue
        for n, target in wiki_targets(text):
            note, _, heading = target.partition("#")
            if not note:
                resolved = path
            else:
                resolved = repo.resolve_wiki(path, note)
                if resolved is None:
                    problems.append(f"{path}:{n}: broken wikilink: [[{target}]]")
                    continue
                if isinstance(resolved, tuple):
                    problems.append(f"{path}:{n}: ambiguous wikilink [[{target}]]: write the path from the vault "
                                    f"root, one of {', '.join(resolved[1])}")
                    continue
            heading = heading.split("^", 1)[0].strip()  # block references are not checked
            if heading and resolved.endswith(".md") and wiki_heading_key(heading) not in repo.headings(resolved)[1]:
                problems.append(f"{path}:{n}: missing heading #{heading} in {resolved}")
    return len(notes)


def check_canvas(repo, problems):
    boards = [p for p in repo.files if p.startswith(VAULT + "/") and p.endswith(".canvas")]
    for path in boards:
        try:
            data = json.loads(read_text(os.path.join(repo.root, path)) or "{}")
        except json.JSONDecodeError as e:
            problems.append(f"{path}:{e.lineno}: not valid JSON: {e.msg}")
            continue
        for node in data.get("nodes", []):
            if node.get("type") == "file":
                target = os.path.normpath(os.path.join(VAULT, node.get("file", "")))
                if not repo.exists(target):
                    problems.append(f"{path}:1: file card {node.get('id')} points to a missing file: {node.get('file')}")
    return len(boards)


def check_thai(repo, problems):
    checked = 0
    for path in repo.files:
        if path in THAI_ALLOWED_FILES:
            continue
        text = read_text(os.path.join(repo.root, path))
        if text is None:
            continue
        checked += 1
        for n, line in enumerate(text.splitlines(), 1):
            if any(THAI.match(c) and c not in THAI_ALLOWED_CHARS for c in line):
                problems.append(f"{path}:{n}: Thai text (write it in English, or add the file to the allow-list in "
                                f".github/scripts/docs-check.py with a reason)")
    return checked


def linked_from(repo, index):
    """Every repo path that the index links to, by Markdown link or wikilink."""
    text = read_text(os.path.join(repo.root, index)) or ""
    out = set()
    for _, line in markdown_lines(text):
        for m in LINK_RE.finditer(line):
            target = unquote(m.group(1).partition("#")[0])
            if target and not SCHEME_RE.match(target):
                out.add(os.path.normpath(os.path.join(os.path.dirname(index), target)))
    for _, target in wiki_targets(text):
        resolved = repo.resolve_wiki(index, target.partition("#")[0])
        if isinstance(resolved, str):
            out.add(resolved)
    return out


def check_index(repo, problems, index, pattern, kind):
    if index not in repo.files:
        problems.append(f"{index}:1: {kind} index missing")
        return 0
    linked = linked_from(repo, index)
    items = {}
    for p in repo.files:
        m = pattern.match(p)
        if m:
            items.setdefault(m.group(1), set()).add(p)
    for name, paths in sorted(items.items()):
        folder = os.path.dirname(min(paths, key=len)) if kind == "experiment" else None
        targets = paths | ({folder, f"{folder}/README.md"} if folder else set())
        if not targets & linked:
            problems.append(f"{min(paths)}:1: {kind} {name} not linked from the {kind} index {index}")
    return len(items)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--repo", default=os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")))
    args = ap.parse_args()
    repo = Repo(args.repo, tracked_files(args.repo))
    problems = []
    n_md = check_links(repo, problems)
    n_notes = check_wikilinks(repo, problems)
    n_boards = check_canvas(repo, problems)
    n_text = check_thai(repo, problems)
    n_adr = check_index(repo, problems, ADR_INDEX, ADR_FILE_RE, "ADR")
    n_exp = check_index(repo, problems, EXP_INDEX, EXP_DIR_RE, "experiment")
    for p in problems:
        print(p)
    print(f"docs-check: {n_md} Markdown files, {n_notes} vault notes, {n_boards} canvas boards, {n_text} text files, "
          f"{n_adr} ADRs, {n_exp} experiments checked; {len(problems)} problem(s)", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
