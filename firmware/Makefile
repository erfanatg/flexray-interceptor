# Tests of the safety core on a computer: make test
# The core itself needs no build of its own. Add safety_core.c, frame_check.c and command_check.c to your firmware.

CC ?= cc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
CORE = safety_core.c frame_check.c command_check.c
FILES = $(CORE) test/board.c test/test.c
HEADERS = safety_core.h frame_check.h command_check.h test/board.h

test: build/test build/test_listen
	./build/test test/data/audi_q8_2019.csv
	./build/test_listen

build/test: $(FILES) $(HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(FILES)

build/test_listen: $(FILES) $(HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -DSC_LISTEN_ONLY -o $@ $(FILES)

clean:
	rm -rf build

.PHONY: test clean
