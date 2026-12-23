CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2

OBJECTS = src/report.o src/lexer.o src/main.o
HEADERS = src/report.h src/lexer.h

all: cx

cx: $(OBJECTS)
	$(CC) $(CFLAGS) -o $@ $(OBJECTS)

src/%.o: src/%.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

test: all
	./test.sh

clean:
	rm -f src/*.o cx cx.exe

.PHONY: all test clean
