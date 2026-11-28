#!/usr/bin/env python3
"""Repository hygiene checks for PoolSnorkeler. Plain CPython, no Unreal needed.

    python3 Scripts/check_repo.py

Run from anywhere inside the repository. Exits non-zero and lists every problem it finds. CI runs it
on every pull request (.github/workflows/ci.yml). It checks only tracked files.

Checks:
  1. No signing material or secrets files are tracked (keystores, provisioning profiles, .env, ...).
  2. No password-like ini keys carry a value in tracked Config/*.ini files.
  3. No Epic sample content (the template mannequin, Starter Content) is tracked.
  4. Every tracked binary-type file is routed through Git LFS by .gitattributes, and no other tracked
     file is larger than MAX_PLAIN_BYTES. README images under docs/images/ are the exception: they
     stay in plain git so the README renders without LFS, and each must be under MAX_README_IMAGE_BYTES.
  5. CLAUDE.md imports AGENTS.md, so every agent reads the same rules.
"""
import os
import re
import subprocess
import sys

MAX_PLAIN_BYTES = 2 * 1024 * 1024
MAX_README_IMAGE_BYTES = 300 * 1024
README_IMAGES = "docs/images/"

FORBIDDEN_NAME = re.compile(
    r"(\.keystore|\.jks|\.p12|\.pfx|\.mobileprovision|\.provisionprofile|\.pem|\.key|\.cer|\.certSigningRequest)$"
    r"|(^|/)\.env(\..*)?$|(^|/)keystore\.properties$|(^|/)Config/UserEngine\.ini$|(^|/)google-services\.json$"
    r"|(^|/)GoogleService-Info\.plist$|(^|/)play-service-account.*\.json$",
    re.IGNORECASE,
)
ALLOWED_NAME = re.compile(r"\.example$", re.IGNORECASE)

SECRET_INI_KEY = re.compile(
    r"^\s*\+?(KeyStorePassword|KeyPassword|StorePassword|Password|ApiKey|APIKey|ClientSecret|AuthToken|SecurityToken)\s*=\s*(\S.*)$",
    re.IGNORECASE,
)

EPIC_CONTENT = re.compile(r"^Content/(Characters/Mannequins|StarterContent|ThirdPerson|LevelPrototyping)/")

LFS_EXTENSIONS = {
    ".uasset", ".umap", ".wav", ".mp3", ".ogg", ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd",
    ".exr", ".hdr", ".mp4", ".mov", ".fbx", ".obj", ".3ds", ".blend", ".ttf", ".otf", ".zip", ".7z",
}


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout


def main():
    root = git("rev-parse", "--show-toplevel").strip()
    os.chdir(root)
    files = [f for f in git("ls-files", "-z").split("\0") if f]
    problems = []

    for f in files:
        if FORBIDDEN_NAME.search(f) and not ALLOWED_NAME.search(f):
            problems.append(f"{f}: signing material or secrets file is tracked")
        if EPIC_CONTENT.match(f):
            problems.append(f"{f}: Epic sample content must not be committed (see NOTICE)")

    for f in files:
        if f.startswith("Config/") and f.lower().endswith(".ini") and os.path.isfile(f):
            with open(f, encoding="utf-8", errors="replace") as fh:
                for n, line in enumerate(fh, 1):
                    m = SECRET_INI_KEY.match(line)
                    if m and not m.group(2).strip().startswith(("<", ";")):
                        problems.append(f"{f}:{n}: {m.group(1)} has a value; secrets go in Config/UserEngine.ini")

    for f in files:
        if f.startswith(README_IMAGES) and os.path.isfile(f):
            size = os.path.getsize(f)
            if size > MAX_README_IMAGE_BYTES:
                problems.append(f"{f}: {size // 1024} KiB README image; resize it under "
                                f"{MAX_README_IMAGE_BYTES // 1024} KiB")
    binary = [f for f in files if os.path.splitext(f)[1].lower() in LFS_EXTENSIONS
              and not f.startswith(README_IMAGES)]
    if binary:
        out = subprocess.run(["git", "check-attr", "filter", "-z", "--stdin"], input="\0".join(binary),
                             check=True, capture_output=True, text=True).stdout.split("\0")
        for path, _attr, value in zip(out[0::3], out[1::3], out[2::3]):
            if value != "lfs":
                problems.append(f"{path}: binary file is not routed through Git LFS in .gitattributes")
    for f in files:
        if f in binary or not os.path.isfile(f):
            continue
        size = os.path.getsize(f)
        if size > MAX_PLAIN_BYTES:
            problems.append(f"{f}: {size // 1024} KiB plain file; use LFS or generate it from a script")

    if os.path.isfile("CLAUDE.md"):
        with open("CLAUDE.md", encoding="utf-8") as fh:
            head = fh.read(4096)
        if "@AGENTS.md" not in head:
            problems.append("CLAUDE.md: must import @AGENTS.md near the top")
    if not os.path.isfile("AGENTS.md"):
        problems.append("AGENTS.md: missing")

    if problems:
        print(f"check_repo: {len(problems)} problem(s)")
        for p in problems:
            print("  " + p)
        return 1
    print(f"check_repo: ok ({len(files)} tracked files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
