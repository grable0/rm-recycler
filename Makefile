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

help:
	@printf \
"targets:\n\
  rm           builds standalone 'rm' replacement tool\n\
  rmdir        builds standalone 'rmdir' replacement tool\n\
  rundo        builds standalone 'undo' recycle bin restore tool\n\
  rundo        builds standalone 'undo' recycle bin empty\n\
\n\
  recycler     builds unified multi-tool binary\n\
\n\
options:\n\
  INTERACTIVE=$(INTERACTIVE)     enables interactive mode for 'undo'\n\
  LEAVE_INLINE=$(LEAVE_INLINE)    leaves inline interactive mode in terminal on exit\n\
  UNIFIED=$(UNIFIED)         builds unified multi-tool binary\n\
  DEBUG=$(DEBUG)           builds with debug flags\n\
"

clean:
	rm -f *.exe *.o

.PHONY: all clean help
