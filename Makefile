CFLAGS = -Wall -Wextra -Oz -D__USE_MINGW_ANSI_STDIO=0 -DNDEBUG
LDFLAGS = -s
LDLIBS = -lshell32 -lole32 -luuid

ifeq ($(INTERACTIVE),1)
  CFLAGS += -DUNDO_INTERACTIVE_MODE
endif

ifeq ($(LEAVE_INLINE),1)
  CFLAGS += -DUNDO_LEAVE_INLINE
endif

ifeq ($(UNIFIED),1)
  CFLAGS += -DRECYCLER_UNIFIED
endif

ifneq ($(NOFORCE),1)
	CFLAGS += -DRM_FORCE_DELETE
	CFLAGS += -DRMDIR_FORCE_DELETE
endif

ifeq ($(DEBUG),1)
  CFLAGS += -Og -UNDEBUG
  LDFLAGS = -g
endif


# When UNIFIED=1, build recycler instead of individual tools
ifeq ($(UNIFIED),1)
  all: recycler
else
  all: rm rmdir undo empty
endif

rm: rm.o utils.o
rmdir: rmdir.o utils.o
undo: undo.o utils.o
empty: empty.o utils.o

recycler: CFLAGS += -DRECYCLER_UNIFIED
recycler: recycler.o rm.o rmdir.o undo.o empty.o utils.o

# --- install ---------------------------------------------------------------
# Windows has no standard install directory, so PREFIX is required:
#   make install PREFIX=C:/tools/recycler
#   make UNIFIED=1 install PREFIX=C:/tools/recycler
INSTALL_TOOL = recycler
INSTALL_LINKS = rm rmdir undo empty
INSTALLDIR = $(PREFIX)/bin

install: all
	@if [ -z "$(PREFIX)" ]; then \
	  printf "make install: PREFIX is required (Windows has no default install dir)\n" >&2; \
	  printf "usage: make [UNIFIED=1] PREFIX=<dir> install\n" >&2; \
	  exit 1; \
	fi
	@eval installdir="$(INSTALLDIR)"; \
	installdir="$${installdir/#\~/$$HOME}"; \
	mkdir -p "$$installdir" || exit 1; \
	if [ "$(UNIFIED)" = "1" ]; then \
	  cp -f "./$(INSTALL_TOOL).exe" "$${installdir}/" || exit 1; \
	  echo "installed $${installdir}/$(INSTALL_TOOL).exe"; \
		for t in $(INSTALL_LINKS); do \
		  ln -sf "$${installdir}/$(INSTALL_TOOL).exe" "$${installdir}/$$t.exe" 2>/dev/null \
		  || ln -f "$${installdir}/$(INSTALL_TOOL).exe" "$${installdir}/$$t.exe" 2>/dev/null \
		  || cp -f "./$(INSTALL_TOOL).exe" "$${installdir}/$$t.exe" \
		  || exit 1; \
		  if readlink "$${installdir}/$$t.exe" >/dev/null; then \
		  	echo "installed $${installdir}/$$t.exe -> $${installdir}/$(INSTALL_TOOL).exe"; \
		  else \
		  	echo "installed $${installdir}/$$t.exe"; \
		  fi \
		done \
	else \
		for t in $(INSTALL_LINKS); do \
			cp -f "./$${t}.exe" "$${installdir}/$$t.exe" || exit 1; \
			echo "installed $${installdir}/$$t.exe"; \
		done \
	fi

uninstall:
	@if [ -z "$(PREFIX)" ]; then \
	  printf "make uninstall: PREFIX is required (Windows has no default install dir)\n" >&2; \
	  printf "usage: make [UNIFIED=1] PREFIX=<dir> uninstall\n" >&2; \
	  exit 1; \
	fi
	@eval installdir="$(INSTALLDIR)"; \
	installdir="$${installdir/#\~/$$HOME}"; \
	if [ "$(UNIFIED)" = "1" ]; then \
		rm -f "$${installdir}/$(INSTALL_TOOL).exe" && echo "removed $${installdir}/$(INSTALL_TOOL).exe"; \
	fi; \
	for t in $(INSTALL_LINKS); do \
		rm -f "$${installdir}/$$t.exe" && echo "removed $${installdir}/$$t.exe" || exit 1; \
	done

help:
	@printf \
"targets:\n\
  rm           builds standalone 'rm' replacement tool\n\
  rmdir        builds standalone 'rmdir' replacement tool\n\
  undo         builds standalone 'undo' recycle bin restore tool\n\
  empty        builds standalone 'empty' recycle bin tool\n\
  recycler     builds unified multi-tool binary\n\
\n\
  install      install tools to PREFIX/bin (PREFIX required)\n\
  uninstall    uninstall tools from PREFIX/bin (PREFIX required)\n\
\n\
options:\n\
  INTERACTIVE=$(INTERACTIVE)           enables interactive mode for 'undo'\n\
  LEAVE_INLINE=$(LEAVE_INLINE)          leaves inline interactive mode in terminal on exit\n\
  UNIFIED=$(UNIFIED)               builds unified multi-tool binary\n\
	NOFORCE=$(NOFORCE)               disables force delete -F flag for 'rm' and 'rmdir'\n\
  DEBUG=$(DEBUG)                 builds with debug flags\n\
  INSTALLDIR=$(INSTALLDIR)\n\
"

clean:
	rm -f *.exe *.o

.PHONY: all clean help install uninstall
