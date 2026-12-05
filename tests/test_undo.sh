#!/bin/bash
#
# Tests for the undo restore path: destination-existence checking,
# conflict resolution (overwrite / rename / ignore / abort), quiet-mode
# auto-rename, and recursive recreation of missing parent directories.
#
# Run from the project root (the directory containing undo.exe and rm.exe):
#     bash tests/test_undo.sh
#
# These are integration tests against the real Recycle Bin: files are moved
# to the bin with rm.exe and restored with undo.exe.
#
# IMPORTANT: on this system `rm`/`rmdir` on PATH are the project's own
# bin-aware tools, so a plain `rm -rf` would move things INTO the bin. Every
# real (non-bin) deletion below therefore uses `busybox rm`, which removes
# files outright. The test dir name is unique per run (PID) so leftover bin
# entries from an earlier/failed run can never trigger undo's
# "Multiple items match" prompt.

print_result() {
    if [ $1 -eq 0 ]; then
        echo "PASS: $2"
    else
        echo "FAIL: $2"
        exit 1
    fi
}

# Convert an absolute POSIX path (/c/foo/bar) to a Windows path (C:\foo\bar).
# undo matches the original path stored in the bin, which uses backslashes.
to_win() {
    if command -v cygpath >/dev/null 2>&1; then
        cygpath -w "$1"
        return
    fi
    local abs="$1"
    local drive
    drive="$(echo "${abs:1:1}" | tr 'a-z' 'A-Z')"
    local rest="${abs:3}"
    printf '%s:\\%s\n' "$drive" "$(echo "$rest" | sed 's|/|\\|g')"
}

UNDO="./undo.exe"
RM="./rm.exe"
TEST_DIR="test_undo_env_$$"

if [ ! -f "$UNDO" ]; then
    echo "Error: undo.exe not found! (run from the project root)"
    exit 1
fi
if [ ! -f "$RM" ]; then
    echo "Error: rm.exe not found! (run from the project root)"
    exit 1
fi
if ! command -v busybox >/dev/null 2>&1; then
    echo "Error: busybox not found (needed for non-bin deletions)"
    exit 1
fi

busybox rm -rf "$TEST_DIR"
mkdir -p "$TEST_DIR"
ABS="$PWD/$TEST_DIR"
# Remove the on-disk test dir on any exit (normal or failure).
trap 'busybox rm -rf "$ABS" 2>/dev/null' EXIT

# Windows path of a file directly under the test dir.
w() { to_win "$ABS/$1"; }
# Move a file to the Recycle Bin (setup helper; file must exist).
bin() { "$RM" "$1" >/dev/null 2>&1; }

echo "Starting undo restore tests..."

# ------------------------------------------------------------------
# Test 1: basic restore by path, no conflict
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t1.txt"
bin "$ABS/t1.txt"
if [ -f "$ABS/t1.txt" ]; then
    print_result 1 "restore by path (no conflict) [setup]"
fi
"$UNDO" "$(w t1.txt)" >/dev/null
if [ -f "$ABS/t1.txt" ] && grep -q "bin-content" "$ABS/t1.txt"; then
    print_result 0 "restore by path (no conflict)"
else
    print_result 1 "restore by path (no conflict)"
fi
busybox rm -f "$ABS/t1.txt"

# ------------------------------------------------------------------
# Test 2: quiet mode (-q) auto-renames on conflict, never prompts
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t2.txt"
bin "$ABS/t2.txt"
echo "local-content" > "$ABS/t2.txt"   # destination now exists -> conflict
"$UNDO" -q "$(w t2.txt)" >/dev/null
if [ -f "$ABS/t2.txt" ] && [ -f "$ABS/t2 (1).txt" ] \
   && grep -q "local-content" "$ABS/t2.txt" \
   && grep -q "bin-content" "$ABS/t2 (1).txt"; then
    print_result 0 "quiet mode auto-rename on conflict"
else
    print_result 1 "quiet mode auto-rename on conflict"
fi
busybox rm -f "$ABS/t2.txt" "$ABS/t2 (1).txt"

# ------------------------------------------------------------------
# Test 3: interactive rename ([r]) appends (1) and keeps the local file
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t3.txt"
bin "$ABS/t3.txt"
echo "local-content" > "$ABS/t3.txt"
echo "r" | "$UNDO" "$(w t3.txt)" >/dev/null
if [ -f "$ABS/t3.txt" ] && [ -f "$ABS/t3 (1).txt" ] \
   && grep -q "local-content" "$ABS/t3.txt" \
   && grep -q "bin-content" "$ABS/t3 (1).txt"; then
    print_result 0 "interactive rename (r) on conflict"
else
    print_result 1 "interactive rename (r) on conflict"
fi
busybox rm -f "$ABS/t3.txt" "$ABS/t3 (1).txt"

# ------------------------------------------------------------------
# Test 4: interactive overwrite ([o]) permanently replaces the local file
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t4.txt"
bin "$ABS/t4.txt"
echo "stale-content" > "$ABS/t4.txt"
echo "o" | "$UNDO" "$(w t4.txt)" >/dev/null
if [ -f "$ABS/t4.txt" ] && grep -q "bin-content" "$ABS/t4.txt" \
   && [ ! -f "$ABS/t4 (1).txt" ]; then
    print_result 0 "interactive overwrite (o) on conflict"
else
    print_result 1 "interactive overwrite (o) on conflict"
fi
busybox rm -f "$ABS/t4.txt"

# ------------------------------------------------------------------
# Test 5: interactive ignore ([i]) leaves the local file untouched
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t5.txt"
bin "$ABS/t5.txt"
echo "local-content" > "$ABS/t5.txt"
echo "i" | "$UNDO" "$(w t5.txt)" >/dev/null
if [ -f "$ABS/t5.txt" ] && grep -q "local-content" "$ABS/t5.txt" \
   && [ ! -f "$ABS/t5 (1).txt" ]; then
    print_result 0 "interactive ignore (i) on conflict"
else
    print_result 1 "interactive ignore (i) on conflict"
fi
# The ignored entry is still in the bin; consume it so the bin is left clean.
busybox rm -f "$ABS/t5.txt"
"$UNDO" "$(w t5.txt)" >/dev/null
busybox rm -f "$ABS/t5.txt"

# ------------------------------------------------------------------
# Test 6: interactive abort ([a]) stops and reports failure
# ------------------------------------------------------------------
echo "bin-content" > "$ABS/t6.txt"
bin "$ABS/t6.txt"
echo "local-content" > "$ABS/t6.txt"
# Suppress undo's expected "restore aborted" stderr message; this test
# verifies the exit code and file state, not the message.
echo "a" | "$UNDO" "$(w t6.txt)" >/dev/null 2>&1
RET=$?
if [ -f "$ABS/t6.txt" ] && grep -q "local-content" "$ABS/t6.txt" \
   && [ ! -f "$ABS/t6 (1).txt" ] && [ $RET -ne 0 ]; then
    print_result 0 "interactive abort (a) on conflict"
else
    print_result 1 "interactive abort (a) on conflict"
fi
# The aborted entry is still in the bin; consume it so the bin is left clean.
busybox rm -f "$ABS/t6.txt"
"$UNDO" "$(w t6.txt)" >/dev/null
busybox rm -f "$ABS/t6.txt"

# ------------------------------------------------------------------
# Test 7: missing parent directories are recreated recursively
# ------------------------------------------------------------------
mkdir -p "$ABS/t7dir/nested"
echo "nested-content" > "$ABS/t7dir/nested/t7.txt"
bin "$ABS/t7dir/nested/t7.txt"
busybox rm -rf "$ABS/t7dir"   # real delete: parents gone from disk, NOT in bin
"$UNDO" "$(to_win "$ABS/t7dir/nested/t7.txt")" >/dev/null
if [ -f "$ABS/t7dir/nested/t7.txt" ] && grep -q "nested-content" "$ABS/t7dir/nested/t7.txt"; then
    print_result 0 "recursive parent-directory recreation"
else
    print_result 1 "recursive parent-directory recreation"
fi
busybox rm -rf "$ABS/t7dir"

# ------------------------------------------------------------------
busybox rm -rf "$TEST_DIR"
echo "All undo restore tests passed!"
