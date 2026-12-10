#!/usr/bin/env python3
"""Build matrix for the fork's repeater release.

Reads `pio project config --json-output` from stdin, picks every repeater env (also the
bridge, ethernet and other variants), groups them by platform and splits them into chunks.
Envs ending in "_" are disabled upstream and are skipped.

With --existing (a file with one release asset name per line) an env is skipped when the
release already has a file "<env>-<version>-...".
"""
import argparse
import json
import re
import sys

REPEATER = re.compile(r"[_-]repeater(_|$)", re.IGNORECASE)
PLATFORM = re.compile(r"(ESP32|NRF52|STM32|RP2040)_PLATFORM")


def platform_of(options):
    for key, value in options:
        if key == "build_flags":
            for flag in value:
                match = PLATFORM.search(flag)
                if match:
                    return match.group(1)
    return None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--chunk-size", type=int, default=8)
    parser.add_argument("--version", default="")
    parser.add_argument("--existing", help="file with release asset names, one per line")
    parser.add_argument("--only", default="", help="space separated env names, overrides the selection")
    args = parser.parse_args()

    config = json.load(sys.stdin)
    envs = {}
    for section, options in config:
        if not section.startswith("env:"):
            continue
        name = section[4:]
        platform = platform_of(options)
        if platform is None:
            continue
        envs[name] = platform

    if args.only.strip():
        wanted = args.only.split()
        unknown = [name for name in wanted if name not in envs]
        if unknown:
            sys.exit(f"unknown env(s): {' '.join(unknown)}")
    else:
        wanted = [n for n in envs if REPEATER.search(n) and not n.endswith("_")]

    if args.existing:
        with open(args.existing) as f:
            assets = [line.strip() for line in f if line.strip()]
        wanted = [n for n in wanted if not any(a.startswith(f"{n}-{args.version}-") for a in assets)]

    chunks = []
    by_platform = {}
    for name in sorted(wanted, key=str.lower):
        by_platform.setdefault(envs[name], []).append(name)
    for platform in sorted(by_platform):
        names = by_platform[platform]
        for i in range(0, len(names), args.chunk_size):
            part = names[i:i + args.chunk_size]
            chunks.append({"name": f"{platform.lower()}-{i // args.chunk_size + 1}", "platform": platform.lower(),
                           "envs": " ".join(part)})

    print(json.dumps(chunks))
    print(f"{len(wanted)} envs in {len(chunks)} chunks", file=sys.stderr)


if __name__ == "__main__":
    main()
