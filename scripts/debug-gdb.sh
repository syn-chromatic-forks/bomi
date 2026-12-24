#!/bin/bash
# Runs bomi-console.exe under gdb and prints a backtrace if it crashes. Started by "DEBUG.bat gdb".
cd "$(dirname "$0")/../bomi-build" || exit 1
command -v gdb >/dev/null || pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-gdb
script=$(mktemp)
cat > "$script" <<'EOF'
set pagination off
set print thread-events off
handle SIGSEGV stop print
run --log-level trace
echo \n===== CRASHING THREAD =====\n
bt 30
echo \n===== ALL THREADS =====\n
thread apply all bt 12
quit
EOF
gdb -q -batch -x "$(cygpath -m "$script")" ./bomi-console.exe
rm -f "$script"
