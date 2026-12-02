# PlatformIO pre-build script: bake the gateway's enrollment key into
# firmware you flash yourself, so a new or factory-reset calculator only
# needs Wi-Fi + a name to register (no setup PIN).
#
# Source: $CALCCHAT_ENROLL_KEY, then ../backend/.enroll-key (written by
# backend/scripts/setup.sh / upgrade.sh, git-ignored).
# Public builds (scripts/release.sh sets CALCCHAT_PUBLIC_BUILD=1) get NO key:
# release images on GitHub are public. A board keeps the key in NVS after its
# first own-build boot, so OTA updates to public images don't lose it.
import os
import re

Import("env")  # noqa: F821  (provided by PlatformIO)

key = ""
if os.environ.get("CALCCHAT_PUBLIC_BUILD", "") != "1":
    key = os.environ.get("CALCCHAT_ENROLL_KEY", "").strip()
    path = os.path.join(env.subst("$PROJECT_DIR"), "..", "backend", ".enroll-key")  # noqa: F821
    if not key and os.path.exists(path):
        with open(path) as f:
            key = f.read().strip()
    key = key.lower()
    if key and not re.fullmatch(r"[0-9a-f]{64}", key):
        print("enroll_key.py: ignoring malformed enrollment key")
        key = ""

print("enroll_key.py: enrollment key %s" % ("baked in" if key else "none (setup PIN needed)"))
env.Append(CPPDEFINES=[("CC_ENROLL_KEY", env.StringifyMacro(key))])  # noqa: F821
