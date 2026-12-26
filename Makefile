CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -pthread
LDLIBS  ?= -lm
SRC      = src/pp_main.c src/codec_ts.c src/ts_grid.c src/ts_table.c src/ts_join.c src/ts_mix.c src/codec_lz.c src/codec_vid.c \
           src/block_max.c src/cm.c src/codec_cm.c src/codec_csv.c src/codec_tsx.c src/codec_vidx.c \
           src/codec_mp3.c src/mp3_parse.c src/mp3_predict.c \
           src/codec_pack.c src/codec_jpg.c src/jpg_parse.c src/codec_dfl.c src/dfl_path.c src/deflate.c
BIN      = pp

$(BIN): $(SRC) $(wildcard src/*.h)
	$(CC) $(CFLAGS) -o $(BIN) $(SRC) $(LDLIBS)

.PHONY: test test-san test-fuzz fuzz test-heavy corpus demo demo-video bench-max bench-max-check clean
test: $(BIN)
	sh tests/test-roundtrip.sh
	sh tests/test-max.sh
	sh tests/test-pack.sh
	sh tests/test-csv.sh
	sh tests/test-ts.sh

# The same tests on a build that stops at any out-of-bounds access and any
# undefined operation. The exit code sets that apart from a refused archive.
test-san: $(SRC) $(wildcard src/*.h)
	$(CC) -g -O2 -std=c99 -Wall -Wextra -pthread -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -o pp-san $(SRC) $(LDLIBS)
	export PP=./pp-san ASAN_OPTIONS=exitcode=99 UBSAN_OPTIONS=exitcode=99; \
	    sh tests/test-roundtrip.sh && sh tests/test-max.sh && sh tests/test-pack.sh && sh tests/test-csv.sh && \
	    MIX_FLAGS="-g -fsanitize=address,undefined -fno-sanitize-recover=all" sh tests/test-ts.sh

# Damaged blocks against the decoder, with every out-of-bounds access and every
# undefined operation turned into a failure.
FUZZ_ROUNDS ?= 40
test-fuzz: tests/fuzz-decode.c $(SRC) $(wildcard src/*.h)
	$(CC) -g -O2 -std=c99 -Wall -Wextra -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -o fuzz-decode tests/fuzz-decode.c \
	    $(filter-out src/pp_main.c,$(SRC)) $(LDLIBS)
	sh tests/test-fuzz.sh $(FUZZ_ROUNDS)

# Coverage-guided fuzzing: libFuzzer, so clang and its runtime are needed. What
# is found is kept in fuzz-corpus/, and the next run goes on from there.
FUZZ_CC      ?= clang
FUZZ_SECONDS ?= 60
FUZZERS       = block archive roundtrip pack
FUZZ_FLAGS    = -g -O2 -std=gnu99 -pthread -fno-sanitize-recover=all
FUZZ_LIB      = $(patsubst src/%.c,fuzz-obj/%.o,$(filter-out src/pp_main.c src/codec_pack.c,$(SRC)))
fuzz: $(BIN) $(FUZZERS:%=fuzz-%)
	sh tests/fuzz/run.sh $(FUZZ_SECONDS) $(FUZZERS)
fuzz-obj/%.o: src/%.c $(wildcard src/*.h)
	@mkdir -p fuzz-obj
	$(FUZZ_CC) $(FUZZ_FLAGS) -fsanitize=fuzzer-no-link,address,undefined -c -o $@ $<
$(FUZZERS:%=fuzz-%): fuzz-%: tests/fuzz/fuzz-%.c src/pp_main.c src/codec_pack.c $(FUZZ_LIB)
	$(FUZZ_CC) $(FUZZ_FLAGS) -fsanitize=fuzzer,address,undefined -o $@ $< $(FUZZ_LIB) \
	    $(if $(filter pack,$*),,src/codec_pack.c) $(LDLIBS)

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
	rm -f $(BIN) pp-san fuzz-decode $(FUZZERS:%=fuzz-%)
	rm -rf fuzz-obj bench/corpus bench/results.json bench/results-max.csv
