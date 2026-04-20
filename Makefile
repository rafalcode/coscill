CC=gcc
CPP=g++
CFLAGS=-g -Wall

define PROG_WITH_PANGOCAIRO
	${CC} ${CFLAGS} ${ARCHPANGINCS} -o $@ $^ ${ARCHPANGLIBS}
	./$@ $@.png
	feh $@.png
endef

# below included file defines the $EXECUTABLES var.
include executables.mk

# source files beginning
n%: n%.c
	${CC} ${CFLAGS} -o $@ $^ -lm

.PHONY: clean

clean:
	rm -f ${EXECUTABLES}
