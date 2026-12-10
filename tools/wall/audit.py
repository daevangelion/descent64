#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Chinese-wall transcript auditor for Antigravity JSONL transcripts (adapted from ge64).

Scans a clean subagent's transcript.jsonl (and optional transcript_full.jsonl)
against tools/wall/blocklist.txt.

Usage:
    tools/wall/audit.py --agent <name> <path/to/transcript.jsonl> [...]

Exit 0 = PASS (clean); 1 = FAIL (wall violation); 2 = unusable input.
"""

import argparse
import json
import os
import re
import sys

RULE_FILES = (
    "AGENTS.md",
    "docs/PROVENANCE.md",
    "docs/provenance-incidents.md",
    "docs/provenance-audit.md",
    "tools/wall/blocklist.txt",
    "tools/wall/audit.py",
    "tools/run/provcheck.py",
)


def load_patterns(path):
    pats = []
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t", 2)
            if len(parts) != 3 or parts[1] not in ("did", "both"):
                sys.exit(f"{path}:{n}: expected class<TAB>did|both<TAB>regex")
            pats.append((parts[0], parts[1], re.compile(parts[2], re.I)))
    return pats


def is_rule_or_doc_path(p):
    if not isinstance(p, str) or ".." in p:
        return False
    p = p.replace("\\", "/")
    if "/descent64/docs/" in p or p.startswith("docs/"):
        return True
    return any(p == r or p.endswith("/descent64/" + r) for r in RULE_FILES)


def load_rule_lines(repo_root):
    lines = set()
    for rel in RULE_FILES:
        fp = os.path.join(repo_root, rel)
        if os.path.isfile(fp):
            with open(fp, encoding="utf-8", errors="replace") as f:
                for line in f:
                    s = line.strip()
                    if s:
                        lines.add(s)
    return lines


def strip_rule_lines(text, rule_lines):
    kept = []
    for line in text.splitlines():
        bare = re.sub(r"^\s*\d+\s*[:|→\t]\s?", "", line).strip()
        if line.strip() in rule_lines or bare in rule_lines:
            continue
        kept.append(line)
    return "\n".join(kept)


def extract_strings(obj):
    if isinstance(obj, str):
        yield obj
    elif isinstance(obj, dict):
        for v in obj.values():
            yield from extract_strings(v)
    elif isinstance(obj, list):
        for v in obj:
            yield from extract_strings(v)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    repo_root = os.path.dirname(os.path.dirname(here))
    ap = argparse.ArgumentParser()
    ap.add_argument("--agent", required=True)
    ap.add_argument("--blocklist", default=os.path.join(here, "blocklist.txt"))
    ap.add_argument("--max-hits", type=int, default=40)
    ap.add_argument("transcripts", nargs="+")
    a = ap.parse_args()

    pats = load_patterns(a.blocklist)
    rule_lines = load_rule_lines(repo_root)
    hits = []
    calls = 0
    results = 0
    skipped = set()

    def scan(where, idx, tool, text):
        for cls, scope, rx in pats:
            if where == "saw" and scope != "both":
                continue
            m = rx.search(text)
            if m:
                s = max(0, m.start() - 60)
                ctx = " ".join(text[s : m.end() + 60].split())
                hits.append((idx, where, cls, tool, ctx))
                return

    for tpath in a.transcripts:
        try:
            with open(tpath, encoding="utf-8") as f:
                lines = [ln.strip() for ln in f if ln.strip()]
        except OSError as e:
            print(f"wall-audit {a.agent}: UNUSABLE {tpath}: {e}")
            return 2
        if not lines:
            print(f"wall-audit {a.agent}: UNUSABLE {tpath}: empty")
            return 2

        for idx, ln in enumerate(lines, 1):
            try:
                rec = json.loads(ln)
            except ValueError as e:
                print(f"wall-audit {a.agent}: UNUSABLE {tpath}:{idx}: {e}")
                return 2

            tool_calls = []
            tool_results = []

            if isinstance(rec, dict):
                if isinstance(rec.get("tool_calls"), list):
                    for tc_i, tc in enumerate(rec["tool_calls"]):
                        if isinstance(tc, dict):
                            tid = tc.get("id") or f"{idx}:{tc_i}"
                            tname = tc.get("name") or ""
                            targs = tc.get("args") or tc.get("arguments") or {}
                            tool_calls.append((tid, tname, targs))
                elif rec.get("type") not in (
                    "SYSTEM_MESSAGE",
                    "USER_INPUT",
                    "PLANNER_RESPONSE",
                    "CHECKPOINT",
                ):
                    if "content" in rec:
                        tool_results.append((f"{idx}", rec.get("type", ""), rec["content"]))

                parts = rec.get("parts") or rec.get("content") or []
                if isinstance(parts, list):
                    for part in parts:
                        if not isinstance(part, dict):
                            continue
                        if "functionCall" in part:
                            fc = part["functionCall"]
                            tool_calls.append(
                                (fc.get("id", f"{idx}"), fc.get("name", ""), fc.get("args", {}))
                            )
                        elif "functionResponse" in part:
                            fr = part["functionResponse"]
                            tool_results.append(
                                (fr.get("id", f"{idx}"), fr.get("name", ""), fr.get("response", ""))
                            )
                        elif part.get("type") == "toolCall":
                            tool_calls.append(
                                (part.get("id", f"{idx}"), part.get("name", ""), part.get("arguments", {}))
                            )
                if rec.get("type") in ("tool_call", "toolCall", "function_call"):
                    tool_calls.append(
                        (rec.get("id", f"{idx}"), rec.get("name", rec.get("tool", "")), rec.get("arguments", rec.get("args", {})))
                    )
                if rec.get("type") in ("tool_result", "toolResult", "function_response"):
                    tool_results.append(
                        (rec.get("toolCallId", rec.get("id", f"{idx}")), rec.get("name", rec.get("tool", "")), rec.get("content", rec.get("output", rec.get("response", ""))))
                    )
                if "toolName" in rec or "tool" in rec:
                    tname = rec.get("toolName") or rec.get("tool")
                    tid = rec.get("toolCallId") or rec.get("callId") or f"{idx}"
                    if "args" in rec or "arguments" in rec:
                        tool_calls.append((tid, tname, rec.get("args", rec.get("arguments", {}))))
                    if "result" in rec or "output" in rec:
                        tool_results.append((tid, tname, rec.get("result", rec.get("output", ""))))

            for tid, tname, targs in tool_calls:
                calls += 1
                if tname in ("read_file", "read") and isinstance(targs, dict):
                    if is_rule_or_doc_path(targs.get("Path") or targs.get("path")):
                        skipped.add(tid)
                        continue
                scan("did", idx, tname, json.dumps(targs, ensure_ascii=False))

            for tid, tname, tres in tool_results:
                results += 1
                if tid in skipped:
                    continue
                for s in extract_strings(tres):
                    scan("saw", idx, tname, strip_rule_lines(s, rule_lines))

    if calls == 0:
        print(f"wall-audit {a.agent}: UNUSABLE (no tool calls parsed)")
        return 2

    verdict = "FAIL" if hits else "PASS"
    print(
        f"wall-audit {a.agent}: {verdict} calls={calls} results={results} "
        f"skipped-rule-reads={len(skipped)} hits={len(hits)}"
    )
    for idx, where, cls, tool, ctx in hits[: a.max_hits]:
        print(f"  line {idx} {where} [{cls}] {tool}: {ctx}")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
