# Unit tests for the mod's pure logic: codecs, the session on the wire, trades and the
# betting pool. No game and no SDL needed (tests/stubs.c stands in for them), so they
# run anywhere with clang, CI included. The mod itself is built by ./build.sh.
#
#   make test                          # build and run with AddressSanitizer + UBSan
#   HMP_FUZZ_ITERS=500000 make test    # fuzz longer
#   HMP_FUZZ_SEED=0x1234 make test     # another fuzz seed

CC = clang
SAN := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter -Isrc $(SAN)
OUT := build/tests

# map.c is compiled by tests/test_map.c, and mp.c and trade.c by tests/test_mp.c (to
# reach their statics); hook.c (the interposing) and net.c (sockets) are stubbed.
TEST_SRC := $(wildcard tests/*.c)
MOD_SRC := src/race.c src/font.c src/cargo.c src/view.c src/scan.c src/plat.c \
           src/proto.c src/session.c src/records.c src/panel.c src/genes.c src/sound.c \
           src/horsecode.c src/profile.c src/worldmap.c

.PHONY: test clean-tests

test: $(OUT)/hmp_tests
	$(OUT)/hmp_tests

$(OUT)/hmp_tests: $(TEST_SRC) $(MOD_SRC) $(wildcard src/*.c src/*.h tests/*.h)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(TEST_SRC) $(MOD_SRC) -lm

clean-tests:
	rm -rf $(OUT)
