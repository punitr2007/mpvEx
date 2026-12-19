CC      ?= cc
CFLAGS  ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
LDLIBS  += -lm

test_timing: test_timing.c ../src/svpflow_timing.c ../src/svpflow_timing.h
	$(CC) $(CFLAGS) -o $@ test_timing.c ../src/svpflow_timing.c $(LDLIBS)

test_gpu_init: test_gpu_init.c ../src/svpflow_gpu.c ../src/svpflow_gpu.h
	$(CC) $(CFLAGS) -o $@ test_gpu_init.c ../src/svpflow_gpu.c $(LDLIBS) -ldl

test_match: test_match.c ../src/svpflow_gpu.c ../src/svpflow_ref.c ../src/svpflow_ref.h ../src/svpflow_gpu.h ../src/svpflow_spv_match.h ../src/svpflow_spv_match_coarse.h
	$(CC) $(CFLAGS) -o $@ test_match.c ../src/svpflow_gpu.c ../src/svpflow_ref.c $(LDLIBS) -ldl

test_clean: test_clean.c synth.h ../src/svpflow_gpu.c ../src/svpflow_gpu.h ../src/svpflow_ref.h ../src/svpflow_spv_clean.h
	$(CC) $(CFLAGS) -o $@ test_clean.c ../src/svpflow_gpu.c $(LDLIBS) -ldl

test_synth: test_synth.c synth.h ../src/svpflow_gpu.c ../src/svpflow_gpu.h ../src/svpflow_ref.h ../src/svpflow_spv_select.h ../src/svpflow_spv_synth.h
	$(CC) $(CFLAGS) -o $@ test_synth.c ../src/svpflow_gpu.c $(LDLIBS) -ldl

# implicit layers (e.g. frame-generation layers installed on a dev machine) are not part of what is tested
VKENV = VK_LOADER_LAYERS_DISABLE='~implicit~'

check-gpu-init: test_gpu_init
	ASAN_OPTIONS=detect_leaks=0 $(VKENV) ./test_gpu_init
	ASAN_OPTIONS=detect_leaks=0 $(VKENV) VK_ICD_FILENAMES=/nonexistent ./test_gpu_init --expect-null
	@# leaks: driver-internal allocations are out of scope, anything whose stack touches svpflow code is not
	@ASAN_OPTIONS=detect_leaks=1 $(VKENV) ./test_gpu_init > leak.log 2>&1 || true; \
	if grep -qE "svpflow_gpu\.c|test_gpu_init\.c" leak.log; then echo "FAIL: leak in svpflow code"; grep -B3 -A6 -E "svpflow_gpu\.c" leak.log | head -30; exit 1; \
	else echo "PASS: no leaks attributable to svpflow code (driver-internal allocations ignored)"; fi

clean:
	rm -f test_timing test_gpu_init test_match test_clean test_synth leak.log

bench_transfer: bench_transfer.c ../src/svpflow_gpu.c ../src/svpflow_gpu.h
	$(CC) -std=c11 -O2 -o $@ bench_transfer.c ../src/svpflow_gpu.c $(LDLIBS) -ldl

check-match: test_match
	ASAN_OPTIONS=detect_leaks=0 $(VKENV) ./test_match

bench_analyse: bench_analyse.c synth.h ../src/svpflow_gpu.c ../src/svpflow_gpu.h
	$(CC) -std=c11 -O2 -o $@ bench_analyse.c ../src/svpflow_gpu.c $(LDLIBS) -ldl

check-clean: test_clean
	ASAN_OPTIONS=detect_leaks=0 $(VKENV) ./test_clean

check-synth: test_synth
	ASAN_OPTIONS=detect_leaks=0 $(VKENV) ./test_synth
