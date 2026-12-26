# Source from Git Bash: puts the MSVC x64 tools on PATH. The environment is captured once into build/env_cache.sh.
_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [ ! -f "$_root/build/env_cache.sh" ]; then
  mkdir -p "$_root/build"
  _vs="$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -property installationPath | tr -d '\r')"
  printf '@call "%s\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>&1\r\n@set\r\n' "$_vs" > "$_root/build/env.bat"
  (cd "$_root/build" && cmd //c ".\\env.bat") | tr -d '\r' | python -c '
import sys, shlex
want = {"INCLUDE", "LIB", "LIBPATH"}
for line in sys.stdin:
    k, _, v = line.rstrip("\n").partition("=")
    if k.upper() in want:
        print("export %s=%s" % (k.upper(), shlex.quote(v)))
    if k.upper() == "PATH":
        dirs = [d for d in v.split(";") if "Microsoft Visual Studio" in d or "Windows Kits" in d]
        print("export PATH=%s:\"$PATH\"" % shlex.quote(":".join("/" + d[0].lower() + d[2:].replace("\\", "/") for d in dirs)))
' > "$_root/build/env_cache.sh"
fi
. "$_root/build/env_cache.sh"
