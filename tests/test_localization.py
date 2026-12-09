#!/usr/bin/env python3
"""Checks the menu / HUD string table in SnorkelerLocalization.cpp without Unreal.

Every row must carry ten translations, and every translation must use the same FString::Format
placeholders ({0}, {1}, ...) as the English text: a translation that drops one silently loses a value
on screen (the sub's distance, the formation), and one that adds a placeholder prints it literally.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "Source", "PoolSnorkeler", "SnorkelerLocalization.cpp")
LANGUAGES = 10

ROW = re.compile(r'SNORKELER_TEXT_ROW\(\s*(\w+)\s*,((?:\s*"(?:[^"\\]|\\.)*"\s*,?)+)\)')
STRING = re.compile(r'"((?:[^"\\]|\\.)*)"')
PLACEHOLDER = re.compile(r"\{\d+\}")


def load_rows(text):
    return [(name, STRING.findall(body)) for name, body in ROW.findall(text)]


def problems(rows):
    found = []
    for name, strings in rows:
        if len(strings) != LANGUAGES:
            found.append(f"{name}: {len(strings)} strings, expected {LANGUAGES}")
            continue
        english = sorted(set(PLACEHOLDER.findall(strings[0])))
        for column, translated in enumerate(strings[1:], start=1):
            if sorted(set(PLACEHOLDER.findall(translated))) != english:
                found.append(f"{name}: column {column} uses {PLACEHOLDER.findall(translated)}, English uses {english}")
            if strings[0].strip() and not translated.strip():
                found.append(f"{name}: column {column} is empty")
    return found


def main():
    with open(SOURCE, encoding="utf-8") as handle:
        text = handle.read()
    rows = load_rows(text)
    # Every invocation in the table must parse; a row written in a form the pattern does not read (a
    # comment between strings, say) would otherwise drop out of the check silently.
    invocations = len(re.findall(r"^\s*SNORKELER_TEXT_ROW\(", text, re.MULTILINE))
    assert len(rows) == invocations, f"parsed {len(rows)} of {invocations} SNORKELER_TEXT_ROW rows; make the unread ones plain strings"
    assert len(rows) > 100, f"parsed only {len(rows)} rows; did the table's macro change?"
    # The checker itself must catch a dropped placeholder.
    broken = [("Fake", ["{0} m"] + ["{0} m"] * 8 + ["m"])]
    assert problems(broken), "a dropped placeholder was not reported"
    found = problems(rows)
    for line in found:
        print("FAIL", line)
    if found:
        sys.exit(1)
    print(f"ok: {len(rows)} rows x {LANGUAGES} languages, placeholders consistent")


if __name__ == "__main__":
    main()
