# Makefile - host tests for pure-C modules. Uses system clang. No downloads.
CC ?= cc
CFLAGS ?= -std=c17 -O2 -Wall -Wextra -Werror -pedantic
SRC = src/hash.c src/dns_parser.c src/blocklist_lookup.c src/flash_upload.c src/serial_proto.c src/lru.c src/board_config.c src/update_verify.c src/must_resolve.c src/hostname.c src/doh_proto.c
TST = tests/test_host.c
BIN = build/test_host

.PHONY: all test clean

all: test

$(BIN): $(SRC) $(TST) src/hash.h src/dns_parser.h src/blocklist_lookup.h src/update_verify.h src/must_resolve.h src/hostname.h src/doh_proto.h
	@mkdir -p build
	$(CC) $(CFLAGS) -I. $(SRC) $(TST) -o $(BIN)

test: $(BIN)
	./$(BIN)
	python3 tests/test_blocklist_pipeline.py

clean:
	rm -rf build
