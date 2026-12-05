#!/bin/bash

# Test setup
mkdir -p test_env/a/b/c
mkdir -p test_env/d/e/f
echo "hello" > test_env/file.txt
mkdir test_env/empty_dir
mkdir test_env/non_empty_dir
echo "not empty" > test_env/non_empty_dir/file.txt

echo "--- Running Tests ---"

# 1. Basic Functionality
echo "Test 1: Basic empty dir removal"
./rmdir.exe test_env/empty_dir
if [ -d "test_env/empty_dir" ]; then echo "FAILED: empty_dir still exists"; else echo "PASSED"; fi

# 2. Error Handling: Not a directory
echo "Test 2: Not a directory"
./rmdir.exe test_env/file.txt 2>&1 | grep "Not a directory"
if [ $? -eq 0 ]; then echo "PASSED"; else echo "FAILED"; fi

# 3. Error Handling: Directory not empty
echo "Test 3: Directory not empty"
./rmdir.exe test_env/non_empty_dir 2>&1 | grep "Directory not empty"
if [ $? -eq 0 ]; then echo "PASSED"; else echo "FAILED"; fi

# 4. Force Deletion (Permanent)
echo "Test 4: Permanent deletion (-F)"
./rmdir.exe -F test_env/empty_dir 2>/dev/null # empty_dir was already deleted in Test 1, let's recreate it
mkdir test_env/empty_dir_perm
./rmdir.exe -F test_env/empty_dir_perm
if [ -d "test_env/empty_dir_perm" ]; then echo "FAILED: empty_dir_perm still exists"; else echo "PASSED"; fi

# 5. Parent Removal (-p)
echo "Test 5: Parent removal (-p)"
./rmdir.exe -p test_env/a/b/c
if [ -d "test_env/a" ]; then echo "FAILED: a still exists"; else echo "PASSED"; fi

# 6. Ignore Non-Empty
echo "Test 6: Ignore non-empty"
./rmdir.exe --ignore-fail-on-non-empty test_env/non_empty_dir
if [ $? -eq 0 ]; then echo "PASSED"; else echo "FAILED"; fi

echo "--- Tests Finished ---"
