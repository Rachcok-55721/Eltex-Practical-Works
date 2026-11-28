CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2

all: taxi

taxi: taxi.c
	$(CC) $(CFLAGS) taxi.c -o taxi

clean:
	rm -f taxi

.PHONY: all clean
