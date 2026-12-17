CC      ?= cc
CFLAGS  ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
LDLIBS  += -lm

test_timing: test_timing.c ../src/svpflow_timing.c ../src/svpflow_timing.h
	$(CC) $(CFLAGS) -o $@ test_timing.c ../src/svpflow_timing.c $(LDLIBS)

clean:
	rm -f test_timing
