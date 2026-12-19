# SPDX-License-Identifier: GPL-2.0-only
# The package Makefile passes LDFLAGS=-static for the target build; test/run.sh
# builds a dynamic host binary instead, because LD_PRELOAD (test/fakemtd.c)
# does not work on static programs.
CC ?= gcc
CFLAGS ?= -O2

override CFLAGS += -std=c11 -D_GNU_SOURCE -Wall -Wextra -ffunction-sections -fdata-sections
override LDFLAGS += -Wl,--gc-sections

all: zwrt-nandblk

zwrt-nandblk: zwrt-nandblk.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

clean:
	rm -f *.o zwrt-nandblk

.PHONY: all clean
