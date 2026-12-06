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

all: recycler

recycler: recycler.o rm.o rmdir.o undo.o empty.o utils.o

interactive: CFLAGS += -DUNDO_INTERACTIVE_MODE
interactive: recycler

clean:
	rm -f *.exe *.o

.PHONY: all clean interactive
