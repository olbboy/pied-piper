CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -pthread
LDLIBS  ?= -lm
SRC      = src/pp_main.c src/codec_ts.c src/codec_lz.c src/codec_vid.c
BIN      = pp

$(BIN): $(SRC) src/bitio.h src/crc32.h src/huffman.h src/y4m.h \
       src/codec_ts.h src/codec_lz.h src/codec_vid.h
	$(CC) $(CFLAGS) -o $(BIN) $(SRC) $(LDLIBS)

.PHONY: test test-heavy corpus demo demo-video clean
test: $(BIN)
	sh tests/test-roundtrip.sh

# GB-scale round-trip with a peak-RSS ceiling: guards the streaming invariant.
test-heavy: $(BIN) corpus
	sh tests/test-heavy.sh

corpus:
	@[ -d bench/corpus ] || python3 bench/gen_corpus.py
	@[ -f bench/corpus/video-testsrc2.y4m ] || sh bench/gen_video_corpus.sh

demo: $(BIN)
	sh bench/demo.sh

# What pp does to video, and why: three content classes vs FFV1 and x264.
demo-video: $(BIN)
	sh bench/demo-video.sh

clean:
	rm -f $(BIN)
	rm -rf bench/corpus bench/results.json
