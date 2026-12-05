CFLAGS = -Wall -Wextra -Oz -D__USE_MINGW_ANSI_STDIO=0
LDFLAGS = -s
LDLIBS = -lshell32 -lole32 -luuid

ifeq ($(INTERACTIVE),1)
  CFLAGS += -DUNDO_INTERACTIVE_MODE
endif

ifeq ($(LEAVE_INLINE),1)
  CFLAGS += -DUNDO_LEAVE_INLINE
endif

ifeq ($(DEBUG),1)
  CFLAGS += -Og
  LDFLAGS = -g
endif

all: rm rmdir undo empty

rm: rm.o utils.o
rmdir: rmdir.o utils.o
undo: undo.o utils.o
empty: empty.o utils.o

interactive: CFLAGS += -DUNDO_INTERACTIVE_MODE
interactive: undo

clean:
	rm -f *.exe *.o

.PHONY: all clean interactive
