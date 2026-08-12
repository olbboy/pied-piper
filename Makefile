CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -pthread
SRC      = src/pp_main.c src/codec_ts.c src/codec_lz.c
BIN      = pp

$(BIN): $(SRC) src/bitio.h src/crc32.h src/codec_ts.h src/codec_lz.h
	$(CC) $(CFLAGS) -o $(BIN) $(SRC)

.PHONY: test clean
test: $(BIN)
	sh tests/test-roundtrip.sh

clean:
	rm -f $(BIN)
