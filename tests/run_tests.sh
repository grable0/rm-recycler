#!/bin/bash

# Function to print test results
print_result() {
    if [ $1 -eq 0 ]; then
        echo "PASS: $2"
    else
        echo "FAIL: $2"
        exit 1
    fi
}

# Convert an absolute POSIX path (/c/foo/bar) to a Windows path (C:\foo\bar).
# undo matches the original backslash path stored in the bin.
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

# Setup. The test dir name is unique per run (PID) so leftover bin entries from
# an earlier/failed run can never trigger undo's "Multiple items match" prompt.
# `rm` on PATH is the project's own bin-aware tool, so real (non-bin) deletion
# uses `busybox rm`.
TEST_DIR="test_env_$$"
busybox rm -rf "$TEST_DIR"
mkdir "$TEST_DIR"
RM_EXE="./rm.exe"

if [ ! -f "$RM_EXE" ]; then
    echo "Error: rm.exe not found!"
    exit 1
fi

echo "Starting tests..."

# Test 1: Single file
touch "$TEST_DIR/file1.txt"
"$RM_EXE" "$TEST_DIR/file1.txt" > /dev/null 2>&1
if [ ! -f "$TEST_DIR/file1.txt" ]; then
    print_result 0 "remove single file"
else
    print_result 1 "remove single file"
fi

# Test 2: Non-existent file (no -f)
# We expect an error and non-zero exit code
"$RM_EXE" "$TEST_DIR/non_existent.txt" > /dev/null 2>&1
RET=$?
if [ $RET -ne 0 ]; then
    print_result 0 "remove non-existent file (without -f)"
else
    print_result 1 "remove non-existent file (without -f)"
fi

# Test 3: Non-existent file (with -f)
"$RM_EXE" -f "$TEST_DIR/non_existent.txt" > /dev/null 2>&1
RET=$?
if [ $RET -eq 0 ]; then
    print_result 0 "remove non-existent file (with -f)"
else
    print_result 1 "remove non-existent file (with -f)"
fi

# Test 4: Directory without -r
mkdir "$TEST_DIR/subdir"
touch "$TEST_DIR/subdir/file.txt"
"$RM_EXE" "$TEST_DIR/subdir" > /dev/null 2>&1
RET=$?
if [ $RET -ne 0 ]; then
    print_result 0 "remove directory (without -r)"
else
    print_result 1 "remove directory (without -r)"
fi

# Test 5: Directory with -r
"$RM_EXE" -r "$TEST_DIR/subdir" > /dev/null 2>&1
if [ ! -d "$TEST_DIR/subdir" ]; then
    print_result 0 "remove directory (with -r)"
else
    print_result 1 "remove directory (with -r)"
fi

# Test 6: Interactive mode - 'n'
touch "$TEST_DIR/file_int.txt"
echo "n" | "$RM_EXE" -i "$TEST_DIR/file_int.txt" > /dev/null 2>&1
if [ -f "$TEST_DIR/file_int.txt" ]; then
    print_result 0 "interactive mode (n)"
else
    print_result 1 "interactive mode (n)"
fi

# Test 7: Interactive mode - 'y'
echo "y" | "$RM_EXE" -i "$TEST_DIR/file_int.txt" > /dev/null 2>&1
if [ ! -f "$TEST_DIR/file_int.txt" ]; then
    print_result 0 "interactive mode (y)"
else
    print_result 1 "interactive mode (y)"
fi

# Test 8: Force mode -f
touch "$TEST_DIR/file_force.txt"
"$RM_EXE" -f "$TEST_DIR/file_force.txt" > /dev/null 2>&1
if [ ! -f "$TEST_DIR/file_force.txt" ]; then
    print_result 0 "force mode (-f)"
else
    print_result 1 "force mode (-f)"
fi

# Undo restore tests (destination conflict handling, quiet auto-rename,
# overwrite/rename/ignore/abort, recursive parent-dir recreation).
if [ -f "./undo.exe" ]; then
    bash tests/test_undo.sh || { echo "FAIL: undo restore tests"; exit 1; }
else
    echo "SKIP: undo restore tests (undo.exe not built)"
fi

# Cleanup: the rm tests above moved files into the Recycle Bin. Restore those
# entries (consuming them) so the bin is left clean, then really delete the
# test dir. Real deletion uses `busybox rm` because `rm` on PATH is bin-aware.
if [ -f "./undo.exe" ]; then
    WIN_BASE="$(to_win "$PWD/$TEST_DIR")"
    for f in file1.txt subdir file_int.txt file_force.txt; do
        ./undo.exe "$WIN_BASE\\$f" >/dev/null 2>&1
    done
fi
if command -v busybox >/dev/null 2>&1; then
    busybox rm -rf "$TEST_DIR"
else
    echo "Warning: busybox not found; test dir left in place." >&2
fi
echo "All tests passed!"
