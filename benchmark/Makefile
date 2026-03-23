CC = gcc
CFLAGS = -Wall -Wextra -O2

all: benchmark

benchmark: benchmark.c
	$(CC) $(CFLAGS) -o benchmark benchmark.c

clean:
	rm -f benchmark

.PHONY: all clean
