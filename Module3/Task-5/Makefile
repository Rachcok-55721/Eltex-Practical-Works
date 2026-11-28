CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -O2
LDLIBS = -pthread -lrt
TARGET = task5

all: $(TARGET)

$(TARGET): task5.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
