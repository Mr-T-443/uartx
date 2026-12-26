#!/usr/bin/env python3
"""Cyclomatic Complexity (CC <= 10) auditor for C source files.
Delegates to `lizard` if installed, otherwise uses a deterministic C lexer/counter.
"""
import os
import re
import shutil
import subprocess
import sys

MAX_CC = 10

BRANCH_RE = re.compile(r"\b(if|for|while|case|catch)\b|&&|\|\||\?")
FUNC_HDR_RE = re.compile(
    r"^[a-zA-Z_][\w\s\*]+?\b([a-zA-Z_]\w*)\s*\([^;]*\)\s*\{", re.MULTILINE
)


def strip_comments_and_strings(src: str) -> str:
    out = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                i += 1
        elif c == "/" and i + 1 < n and src[i + 1] == "*":
            i += 2
            while i + 1 < n and not (src[i] == "*" and src[i + 1] == "/"):
                i += 1
            i += 2
        elif c in ('"', "'"):
            q = c
            out.append(q)
            i += 1
            while i < n:
                if src[i] == "\\" and i + 1 < n:
                    i += 2
                elif src[i] == q:
                    i += 1
                    break
                else:
                    i += 1
            out.append(q)
        else:
            out.append(c)
            i += 1
    return "".join(out)


def audit_file(path: str):
    with open(path, "r", encoding="utf-8") as f:
        cleaned = strip_comments_and_strings(f.read())
    results = []
    for m in FUNC_HDR_RE.finditer(cleaned):
        name = m.group(1)
        if name in ("if", "for", "while", "switch", "else"):
            continue
        start = m.end() - 1
        depth = 0
        pos = start
        while pos < len(cleaned):
            if cleaned[pos] == "{":
                depth += 1
            elif cleaned[pos] == "}":
                depth -= 1
                if depth == 0:
                    break
            pos += 1
        body = cleaned[start : pos + 1]
        cc = 1 + len(BRANCH_RE.findall(body))
        results.append((path, name, cc))
    return results


def main() -> int:
    target = sys.argv[1] if len(sys.argv) > 1 else "src"
    if shutil.which("lizard"):
        return subprocess.call(["lizard", "-C", str(MAX_CC), target])

    violations = []
    total_funcs = 0
    max_seen = 0
    for root, _, files in os.walk(target):
        for fn in sorted(files):
            if not fn.endswith(".c"):
                continue
            p = os.path.join(root, fn)
            for path, name, cc in audit_file(p):
                total_funcs += 1
                if cc > max_seen:
                    max_seen = cc
                if cc > MAX_CC:
                    violations.append((path, name, cc))

    print(f"CC Audit: {total_funcs} functions scanned, max CC = {max_seen}, limit = {MAX_CC}")
    for path, name, cc in sorted(violations, key=lambda x: -x[2]):
        print(f"  VIOLATION: {path}:{name} CC={cc} (> {MAX_CC})")
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main())
