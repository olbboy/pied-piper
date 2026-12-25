CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -pthread
LDLIBS  ?= -lm
SRC      = src/pp_main.c src/codec_ts.c src/codec_lz.c src/codec_vid.c \
           src/block_max.c src/cm.c src/codec_cm.c src/codec_tsx.c src/codec_vidx.c \
           src/codec_mp3.c src/mp3_parse.c src/mp3_predict.c src/codec_pack.c src/codec_jpg.c src/jpg_parse.c \
           src/codec_dfl.c src/deflate.c
BIN      = pp

$(BIN): $(SRC) $(wildcard src/*.h)
	$(CC) $(CFLAGS) -o $(BIN) $(SRC) $(LDLIBS)

.PHONY: test test-fuzz test-heavy corpus demo demo-video bench-max bench-max-check clean
test: $(BIN)
	sh tests/test-roundtrip.sh
	sh tests/test-max.sh

# Damaged blocks against the decoder, with every out-of-bounds access and every
# undefined operation turned into a failure.
FUZZ_ROUNDS ?= 40
test-fuzz: tests/fuzz-decode.c $(SRC) $(wildcard src/*.h)
	$(CC) -g -O2 -std=c99 -Wall -Wextra -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -o fuzz-decode tests/fuzz-decode.c \
	    $(filter-out src/pp_main.c,$(SRC)) $(LDLIBS)
	sh tests/test-fuzz.sh $(FUZZ_ROUNDS)

# GB-scale round-trip with a peak-RSS ceiling: guards the streaming invariant.
test-heavy: $(BIN) corpus
	sh tests/test-heavy.sh

corpus:
	@[ -f bench/corpus/MANIFEST.json ] || python3 bench/gen_corpus.py
	@[ -f bench/corpus/video-testsrc2.y4m ] || sh bench/gen_video_corpus.sh

demo: $(BIN)
	sh bench/demo.sh

# What pp does to video, and why: three content classes vs FFV1 and x264.
demo-video: $(BIN)
	sh bench/demo-video.sh

# The slow modes on real files, each named by its SHA-256. The second target
# compresses again and compares every archive with the published run.
BENCH_CSV ?= plans/reports/benchmark-261225-max-results.csv
bench-max: $(BIN) corpus
	python3 bench/bench-max.py fetch
	python3 bench/bench-max.py run bench/results-max.csv
bench-max-check: $(BIN) corpus
	python3 bench/bench-max.py fetch
	python3 bench/bench-max.py check $(BENCH_CSV)

clean:
	rm -f $(BIN) fuzz-decode
	rm -rf bench/corpus bench/results.json bench/results-max.csv
