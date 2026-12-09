# rm-recycler - Windows Recycle Bin Manager

A suite of command-line tools for managing the Windows Recycle Bin. Instead of permanently deleting files and directories, these tools move them into the Recycle Bin — giving you a safety net. You can later restore, inspect, or empty the bin from the terminal.

Built with C and the Win32 API using MinGW.

*Co authored with Qwen3.6 and Qwen4 locally*

---

## 🏗️ Building the Project

You need `gcc` (e.g., from [w64devkit](https://github.com/skeeto/w64devkit)) and `make`.

The project supports two build modes:

### Standalone Build (Default)
Builds four separate executables: `rm.exe`, `rmdir.exe`, `undo.exe`, and `empty.exe`.

```bash
make
```

### Unified Build
Builds a single `recycler.exe` that dispatches to the appropriate tool based on the executable name or first subcommand.

```bash
make UNIFIED=1
```

### Build Flags
| Flag | Meaning |
|------|---------|
| `UNIFIED=1` | Build unified single binary. |
| `INTERACTIVE=1` | Enable interactive mode (`-I`) for `undo`. |
| `LEAVE_INLINE=1` | Keep the TUI visible after exiting inline mode (default: clear the TUI). |
| `NOFORCE=1` | disable `-F` (Permanent delete) flag for `rm` and `rmdir`. |

```bash
make INTERACTIVE=1 LEAVE_INLINE=1
```

```bash
make UNIFIED=1 INTERACTIVE=1
```

## 📥 Installing

Windows has no standard install directory, so `make install` requires `PREFIX`;
tools are placed in `$(PREFIX)/bin`:

```bash
make PREFIX=C:/tools/recycler install              # standalone tools
make UNIFIED=1 PREFIX=C:/tools/recycler install    # recycler.exe + subtool links
```

For the unified build, `rm.exe`, `rmdir.exe`, `undo.exe` and `empty.exe` are
symlinks to `recycler.exe` (falling back to hard links, then copies, where
symlink creation is not permitted). The dispatcher recognises which tool to run
from the name it was invoked as, so all three forms behave identically.

### Uninstalling

`make uninstall` removes the installed tools from the same `$(PREFIX)/bin`
directory — pass the same `PREFIX` used at install time, and
the same build mode (`UNIFIED=1` also removes `recycler.exe`):

```bash
make uninstall PREFIX=C:/tools/recycler
make UNIFIED=1 uninstall PREFIX=C:/tools/recycler
```

The `bin` directory itself is left in place.

---

## 📦 Standalone Tools

When built with `make`, the following executables are produced:

### `rm.exe` — Move files to the Recycle Bin

```
rm [-irf] [--help] FILE...
```

Moves one or more files (and directories with `-r`) to the Recycle Bin. Mimics BusyBox `rm` argument parsing and error reporting.

| Flag | Meaning |
|------|---------|
| `-i` | Always prompt before removing each file |
| `-f` | Never prompt; ignore nonexistent files |
| `-r`, `-R` | Recurse into directories |
| `-F` |  Permanent delete (bypass Recycle Bin) `build time optional` |
| `-h`, `--help` | Show help and exit |

**Examples**

```bash
rm document.txt                    # move to Recycle Bin
rm -i photo.jpg                    # prompt per file
rm -r build/                       # recurse into directory
```

---

### `rmdir.exe` — Move directories to the Recycle Bin

```
rmdir [-pF] [--ignore-fail-on-non-empty] DIRECTORY...
```

Removes directories by moving them to the Recycle Bin. Supports recursive parent removal, just like `rmdir -p` on Unix.

| Flag | Meaning |
|------|---------|
| `-p` | Remove the directory and all empty ancestors up to the root |
| `-F` | Permanent delete (bypass Recycle Bin) `build time optional` |
| `--ignore-fail-on-non-empty` | Do not error on non-empty directories; silently skip |
| `-h`, `--help` | Show help and exit |

**Examples**

```bash
rmdir empty_folder/                # remove empty directory
rmdir -p a/b/c/                    # remove c, then b (if now empty), then a
rmdir --ignore-fail-on-non-empty dir/   # silently skip if not empty
```

---

### `undo.exe` — Browse and restore items from the Recycle Bin

```
undo [options] [#INDEX | #TAG | PATH]
undo -l [FILTER]
    [--all]
    [--granularity {day,hour,minute}]
    [--sort {time,size,name}]
    [--grouped]
    [-I, --interactive]
    [-N, --inline MODE]
```

`undo` enumerates the Recycle Bin by reading metadata files from the system drive's `$Recycle.Bin` directory, then uses `IFileOperation::MoveItem` to restore entries to their original paths.

**Restoration Modes**

| Argument | Meaning | Examples |
|----------|---------|----------|
| `#INDEX` | Restore the item at the given 1-based index (from `undo -l` output) | `undo 5` |
| `#TAG` | Restore all items in a deletion-time group (case-insensitive, A-Z) | `undo #A` |
| `#X-Y` | Restore a range — either tag range `#A-C` or index range `#1-3` | `undo #1-5` |
| `#*` | Restore all items (quote for shell: `undo '#*'`) | `undo '#*'` |
| `PATH` | Restore by matching the original file path (case-insensitive) | `undo document.pdf` |

**Grouping**

Items deleted at the same time from the same directory are grouped together and tagged `#A` through `#Z`. The `--granularity` flag controls how tightly items are grouped:

- `minute` — same minute
- `hour` — same hour (default)
- `day` — same day

Tag arguments are case-insensitive (`#a` and `#A` are equivalent), but tags are always stored and displayed in uppercase.

**Color Support**

The listing tool supports colored output with `--color`:

```
--color auto        detect terminal (default)
--color always      force color
--color never       disable color
```

Set `NO_COLOR` environment variable to disable color.

**Inline Display**

The interactive mode (`-I`) can render the item list inline at the current cursor position instead of using the terminal's alternate screen buffer. This is useful when you want to keep the command prompt visible above the TUI.

```
--inline auto        use inline mode when the list fits in half the terminal height (default)
--inline always      always use inline mode
--inline never       always use alternate screen buffer
```

When inline mode is active and the full frame exceeds the terminal height, the buffer is pre-scrolled so the TUI renders at the correct position. On exit, the TUI is cleared by default, leaving the terminal clean. Compile with `-DUNDO_LEAVE_INLINE` to keep the TUI visible instead.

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

### `empty.exe` — Empty the Recycle Bin

```
empty [-fq]
```

Queries all drives for the total number of files and size in the Recycle Bin, prompts for confirmation, then empties it.

| Flag | Meaning |
|------|---------|
| `--force`, `-f` | Skip confirmation prompt; empty immediately |
| `--quiet`, `-q` | Suppress all output (errors still go to stderr) |
| `-h`, `--help` | Show help and exit |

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

## 🔄 Unified Tool (`recycler.exe`)

When built with `make UNIFIED=1`, a single `recycler.exe` is produced. It functions as both a **dispatcher** and a **multi-tool**.

### Invocation Methods

#### 1. Subcommand Mode
Pass the tool name as the first argument:

```bash
recycler rm document.txt
recycler rmdir -p empty_folder/
recycler undo -l
recycler empty --force
```

#### 2. Invoker Detection (Direct Execution)
Rename or copy `recycler.exe` to the tool name, and it will automatically detect and forward to the correct handler. This works regardless of case or path:

```bash
cp recycler.exe rm.exe
./rm.exe document.txt                    # forwards to rm handler

cp recycler.exe UNDO.EXE
./UNDO.EXE -l                            # forwards to undo handler (case-insensitive)

cp recycler.exe rmdir.exe
./rmdir.exe -p folder/                   # forwards to rmdir handler
```

#### 3. Help
```bash
recycler --help                          # show unified help
recycler rm --help                       # show rm-specific help
```

### Behavior
All subcommands preserve the exact same argument parsing, flags, and behavior as the standalone tools. There is no functional difference — only a different binary structure.

---

## 🔧 Implementation Details

- All tools are written in C11 and compiled with MinGW.
- `rm` and `rmdir` use `SHFileOperationA` with `FOF_ALLOWUNDO` to send items to the Recycle Bin.
- `undo` reads `$Recycle.Bin\<SID>\$I*` metadata files to enumerate items, then uses `IFileOperation::MoveItem` to restore them.
- `empty` uses `SHQueryRecycleBinA` to query counts and `SHEmptyRecycleBinA` with `SHERB_NOCONFIRMATION`, `SHERB_NOPROGRESSUI`, and `SHERB_NOSOUND` to empty without any UI.
