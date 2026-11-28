CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2
TARGET = task6

all: $(TARGET)

$(TARGET): task6.c
	$(CC) $(CFLAGS) task6.c -o $(TARGET)

clean:
	rm -f $(TARGET)

.PHONY: all clean
