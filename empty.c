/*
 * empty.c -- empty the Windows Recycle Bin.
 *
 * Part of rm-recycler: a clone of BusyBox rm for Windows.
 *
 * Usage:
 *   empty [--force] [--quiet] [--version]
 *
 * Options:
 *   --force, -f    Skip confirmation prompt and empty immediately.
 *   --quiet, -q    Suppress all output (except errors on stderr).
 *   --version      Print version and exit.
 *
 * By default, queries the Recycle Bin on all drives, prints the total
 * number of files and size, asks for confirmation, then empties the bin.
 */

#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include "utils.h"

/* ------------------------------------------------------------------ */
/* Global flags.                                                     */
/* ------------------------------------------------------------------ */

static int g_quiet = 0;   /* --quiet / -q */
static int g_force = 0;   /* --force / -f */

/* ------------------------------------------------------------------ */
/* Query the Recycle Bin on all drives.                               */
/* ------------------------------------------------------------------ */

//desc: Queries SHQueryRecycleBinA on every logical drive and returns
//      the total item count and total size in bytes.
//params: total_files  Out: total number of items across all drives.
//        total_bytes  Out: total bytes used across all drives.
//return: 0 on success, 1 if any drive query failed.
static int query_all_drives(uint64_t *total_files, uint64_t *total_bytes) {
	DWORD drives = GetLogicalDrives();
	*total_files = 0;
	*total_bytes = 0;

	for (int drive = 0; drive < 26; drive++) {
		char root[4];
		root[0] = (char)('A' + drive);
		root[1] = ':';
		root[2] = '\\';
		root[3] = '\0';

		if (!(drives & (1u << drive))) {
			continue;
		}

		SHQUERYRBINFO sqb;
		ZeroMemory(&sqb, sizeof(sqb));
		sqb.cbSize = sizeof(sqb);

		HRESULT hr = SHQueryRecycleBinA(root, &sqb);
		if (SUCCEEDED(hr)) {
			*total_files += (uint64_t)sqb.i64NumItems;
			*total_bytes += (uint64_t)sqb.i64Size;
		}
	}

	return 0;
}

//desc: Empties the Recycle Bin on all drives.
//return: 0 on success, non-zero on failure.
static int do_empty_recycle_bin(void) {
	HRESULT hr = SHEmptyRecycleBinA(NULL, NULL, SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
	return SUCCEEDED(hr) ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* main.                                                              */
/* ------------------------------------------------------------------ */

#ifdef RECYCLER_UNIFIED
int empty_main(int argc, char *argv[]) {
#else
int main(int argc, char *argv[]) {
#endif
	int rc = 0;

	// Parse command-line options manually (only 2 short/long pairs).
	for (int i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "--help") == 0 && strlen(argv[i]) == 6) ||
				strcmp(argv[i], "-h") == 0) {
			printf("Usage: empty [-fq] [--version]\n");
			printf("\nEmpty the Windows Recycle Bin.\n");
			printf("\nOptions:\n");
			printf("  -f, --force    skip confirmation prompt and empty immediately\n");
			printf("  -q, --quiet    suppress all output (errors still go to stderr)\n");
			return 0;
		} else if ((strcmp(argv[i], "--force") == 0 && strlen(argv[i]) == 7) ||
				strcmp(argv[i], "-f") == 0) {
			g_force = 1;
		} else if ((strcmp(argv[i], "--quiet") == 0 && strlen(argv[i]) == 7) ||
					strcmp(argv[i], "-q") == 0) {
			g_quiet = 1;
		} else if ((strcmp(argv[i], "--version") == 0 && strlen(argv[i]) == 9) ||
					strcmp(argv[i], "-V") == 0) {
			printf("empty v0.1\n");
			return 0;
		} else {
			fprintf(stderr, "Usage: empty [--force] [--quiet] [--version]\n");
			return 1;
		}
	}

	// Query all drives for item count and size.
	uint64_t total_files = 0;
	uint64_t total_bytes = 0;

	if (query_all_drives(&total_files, &total_bytes) != 0) {
		fprintf(stderr, "empty: failed to query Recycle Bin\n");
		return 1;
	}

	// Print summary unless quiet.
	if (!g_quiet) {
		char *size_str = human_size((int64_t)total_bytes);
		printf("Recycle Bin contains %" PRIu64 " file(s) (%s).\n",
				total_files, size_str ? size_str : "unknown");
		free(size_str);
	}

	// Confirm unless --force or no files to empty.
	if (!g_force && total_files > 0) {
		printf("Empty Recycle Bin? (y/n) ");
		fflush(stdout);

		int response = getchar();
		if (response == EOF) {
			printf("Aborted.\n");
			return 0;
		}
		// Consume the rest of the line.
		int c;
		while ((c = getchar()) != '\n' && c != EOF) {
			// discard
		}

		if (response != 'y' && response != 'Y') {
			printf("Aborted.\n");
			return 0;
		}
	}

	// Empty the Recycle Bin.
	if (do_empty_recycle_bin() != 0) {
		fprintf(stderr, "empty: failed to empty Recycle Bin\n");
		return 1;
	}

	// Print result unless quiet.
	if (!g_quiet) {
		char *size_str = human_size((int64_t)total_bytes);
		printf("Recycle Bin emptied: %" PRIu64 " file(s) removed (%s).\n",
				total_files, size_str ? size_str : "unknown");
		free(size_str);
	}

	return rc;
}
