#!/usr/bin/env python3
"""Validate the latency property in the built ESP32-S3 production object.

ESP-IDF's PSRAM workaround makes atomic_is_lock_free report false because it
also covers RMW operations. This guard uses only aligned loads and stores.
Reject software-atomic helpers and a call instruction in its read-only check.
Run after the firmware build, with the actual Xtensa objdump and nm in PATH.
"""
import argparse
from pathlib import Path
import re
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("build_dir", type=Path)
parser.add_argument("--prefix", default="xtensa-esp32s3-elf-")
args = parser.parse_args()
obj = args.build_dir / "esp-idf/stratum/CMakeFiles/__idf_stratum.dir/stratum_v1_transport.c.obj"
undefined = subprocess.check_output([args.prefix + "nm", "-u", str(obj)], text=True)
assert not re.search(r"__(?:atomic|sync)_", undefined), undefined
asm = subprocess.check_output([args.prefix + "objdump", "-d", str(obj)], text=True)
match = re.search(r"^[0-9a-f]+ <stratum_v1_transport_guard_job_matches>:\n(.*?)(?=\n\n|\Z)", asm, re.M | re.S)
assert match, "Job check missing from target object"
body = match.group(1)
assert not re.search(r"\b(?:call\w*|s32c1i)\b", body), body
assert re.search(r"\bl32i(?:\.n)?\b", body), body
assert re.search(r"\bmemw\b", body), body
print("PASS: production job check uses an inline aligned load and memory barriers; no calls or software atomic helpers")
print(body)
