CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2
TARGET = task8

all: $(TARGET)

$(TARGET): task8.c
	$(CC) $(CFLAGS) task8.c -o $(TARGET)

clean:
	rm -f $(TARGET)

.PHONY: all clean
