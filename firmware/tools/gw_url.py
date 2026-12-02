# PlatformIO pre-build script: bake the gateway URL (not a secret) into the
# firmware as CC_DEFAULT_GW_URL, so a freshly flashed or factory-reset board
# only needs Wi-Fi + pairing. Source, in order: $CALCCHAT_GW_URL, then
# ../backend/.gateway-url (written by backend/scripts/setup.sh). Tokens are
# never compiled in.
import os
import re

Import("env")  # noqa: F821  (provided by PlatformIO)

url = os.environ.get("CALCCHAT_GW_URL", "").strip()
path = os.path.join(env.subst("$PROJECT_DIR"), "..", "backend", ".gateway-url")  # noqa: F821
if not url and os.path.exists(path):
    with open(path) as f:
        url = f.read().strip()
    if url.startswith("GATEWAY_URL="):        # setup.sh writes KEY=value
        url = url.split("=", 1)[1].strip()

if url and not re.fullmatch(r"https?://[A-Za-z0-9.\-:]+(/[A-Za-z0-9._~\-/]*)?", url):
    print("gw_url.py: ignoring malformed gateway URL")
    url = ""

print("gw_url.py: default gateway URL = %s" % (url or "(none)"))
env.Append(CPPDEFINES=[("CC_DEFAULT_GW_URL", env.StringifyMacro(url))])  # noqa: F821
