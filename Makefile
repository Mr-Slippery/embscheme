CC = gcc
CFLAGS = -Wall -Wextra -std=c99 -g -O2

all: scheme

scheme: main.o scheme.o
	$(CC) $(CFLAGS) -o scheme main.o scheme.o -lm

main.o: main.c scheme.h
	$(CC) $(CFLAGS) -c main.c

scheme.o: scheme.c scheme.h
	$(CC) $(CFLAGS) -c scheme.c

.PHONY: clean test
clean:
	rm -f *.o scheme

test: scheme
	./test.sh
