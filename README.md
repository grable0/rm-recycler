# rm-recycler

A suite of CLI tools for Windows terminal control over the Recycle Bin.

Instead of permanently deleting files and directories, `rm` and `rmdir` move them
into the Windows Recycle Bin — giving you a safety net. `undo` lets you browse
and restore items from it, and `empty` wipes the bin clean.

Built with C and the Win32 API, using MinGW.

---

## Tools

### `rm` — move files to the Recycle Bin

```
rm [-irf] [--help] FILE...
```

Moves one or more files (and directories with `-r`) to the Recycle Bin.
Mimics BusyBox `rm` argument parsing and error reporting.

| Flag | Meaning |
|------|---------|
| `-i` | Always prompt before removing each file |
| `-f` | Never prompt; ignore nonexistent files |
| `-r`, `-R` | Recurse into directories |
| `--help` | Show help and exit |

**Examples**

```bash
rm document.txt                    # move to Recycle Bin
rm -i photo.jpg                    # prompt per file
rm -r build/                       # recurse into directory
```

---

### `rmdir` — move directories to the Recycle Bin

```
rmdir [-pF] DIRECTORY...
```

Removes directories by moving them to the Recycle Bin. Supports recursive
parent removal, just like `rmdir -p` on Unix.

| Flag | Meaning |
|------|---------|
| `-p` | Remove the directory and all empty ancestors up to the root |
| `-F` | Permanent delete (bypass Recycle Bin) |
| `--ignore-fail-on-non-empty` | Do not error on non-empty directories; silently skip |
| `--help` | Show help and exit |

**Examples**

```bash
rmdir empty_folder/                # remove empty directory
rmdir -p a/b/c/                    # remove c, then b (if now empty), then a
rmdir --ignore-fail-on-non-empty dir/   # silently skip if not empty
```

---

### `undo` — browse and restore items from the Recycle Bin

```
undo [-laqg] [-G granularity] [-S sort] [-t tag] [-C color] [-I] [-N MODE] [#INDEX | #TAG | PATH]
    [--tag TAG]                        # restore every item in that deletion-time group (case-insensitive)
undo -l [FILTER]                       # list items in the Recycle Bin
    [--all]                            # restore all items (equivalent to `#*`)
    [--granularity {day,hour,minute}]  # grouping granularity (default: hour)
    [--sort {time,size,name}]          # sort order (default: time, newest first)
    [--grouped]                        # print per-tag counts alongside listing
    [-I, --interactive]                # interactive selection mode (browse and toggle)
    [-N, --inline MODE]                # inline display in interactive mode: auto, always, never (default: auto)
```

`undo` enumerates the Recycle Bin by reading metadata files from the system
drive's `$Recycle.Bin` directory, then uses `IFileOperation::MoveItem` to
restore entries to their original paths.

**Restoration modes**

| Argument | Meaning |
|----------|---------|
| `#INDEX` | Restore the item at the given 1-based index (from `undo -l` output) |
| `#TAG` | Restore all items in a deletion-time group (e.g. `#A`, `#B`; case-insensitive) |
| `#X-Y` | Restore a range — either tag range `#A-C` or index range `#1-3` |
| `#*` | Restore all items (quote for shell: `undo '#*'`) |
| `PATH` | Restore by matching the original file path (case-insensitive) |

**Grouping**

Items deleted at the same time from the same directory are grouped together
and tagged `#A` through `#Z`. The `--granularity` flag controls how tightly
items are grouped:

- `minute` — same minute
- `hour` — same hour (default)
- `day` — same day

Tag arguments are case-insensitive (`#a` and `#A` are equivalent), but tags
are always stored and displayed in uppercase.

**Color support**

The listing tool supports colored output with `--color`:

```
--color auto        detect terminal (default)
--color always      force color
--color never       disable color
```

Set `NO_COLOR` environment variable to disable color.

**Inline display**

The interactive mode (`-I`) can render the item list inline at the current cursor
position instead of using the terminal's alternate screen buffer. This is useful
when you want to keep the command prompt visible above the TUI.

```
--inline auto        use inline mode when the list fits in half the terminal height (default)
--inline always      always use inline mode
--inline never       always use alternate screen buffer
```

When inline mode is active and the full frame exceeds the terminal height, the
buffer is pre-scrolled so the TUI renders at the correct position. On exit, the
TUI is cleared by default, leaving the terminal clean. Compile with
`-DUNDO_LEAVE_INLINE` to keep the TUI visible instead.

**Examples**

```bash
undo -l                                    # list all items
undo -l --sort size                        # sort by file size
undo -l --grouped                          # show group counts
undo 3                                     # restore item #3
undo #A                                    # restore all items in group A
undo #1-5                                  # restore items 1 through 5
undo document.pdf                          # restore by path match
undo --tag B                               # restore group B
undo '#*'                                  # restore everything
undo -I                                    # interactive selection
undo -I -N always                          # interactive with inline display
```

---

### `empty` — empty the Recycle Bin

```
empty [-fq]
```

Queries all drives for the total number of files and size in the Recycle Bin,
prompts for confirmation, then empties it.

| Flag | Meaning |
|------|---------|
| `--force`, `-f` | Skip confirmation prompt; empty immediately |
| `--quiet`, `-q` | Suppress all output (errors still go to stderr) |
| `--help` | Show help and exit |

**Examples**

```bash
empty                                      # prompt before emptying
empty --force                              # empty without asking
empty --quiet                              # silent (useful in scripts)
```

**Output**

```
Recycle Bin contains 50 file(s) (3.3 MB).
Empty Recycle Bin? (y/n) y
Recycle Bin emptied: 50 file(s) removed (3.3 MB).
```

---

## Building

You need `gcc` (e.g., from [w64devkit](https://github.com/skeeto/w64devkit))
and `make`.

```bash
make
```

This builds all four tools: `rm.exe`, `rmdir.exe`, `undo.exe`, and `empty.exe`.

```bash
make clean         # remove all build artifacts
```

### Build flags

| Flag | Meaning |
|------|---------|
| `INTERACTIVE=1` | Enable interactive mode (`-I`) |
| `LEAVE_INLINE=1` | Keep the TUI visible after exiting inline mode (default: clear the TUI) |

```bash
make INTERACTIVE=1 LEAVE_INLINE=1
```

---

## Implementation Details

- All tools are written in C11 and compiled with MinGW.
- `rm` and `rmdir` use `SHFileOperationA` with `FOF_ALLOWUNDO` to send items
  to the Recycle Bin.
- `undo` reads `$Recycle.Bin\<SID>\$I*` metadata files to enumerate items,
  then uses `IFileOperation::MoveItem` to restore them.
- `empty` uses `SHQueryRecycleBinA` to query counts and
  `SHEmptyRecycleBinA` with `SHERB_NOCONFIRMATION`, `SHERB_NOPROGRESSUI`,
  and `SHERB_NOSOUND` to empty without any UI.
