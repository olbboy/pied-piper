CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -pthread
LDLIBS  ?= -lm
SRC      = src/pp_main.c src/codec_ts.c src/codec_lz.c src/codec_vid.c \
           src/block_max.c src/cm.c src/codec_cm.c src/codec_tsx.c src/codec_vidx.c \
           src/codec_mp3.c src/mp3_parse.c src/mp3_predict.c
BIN      = pp

$(BIN): $(SRC) $(wildcard src/*.h)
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
