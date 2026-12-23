CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2

OBJECTS = src/report.o src/arena.o src/lexer.o src/ast.o src/parser.o src/types.o src/checker.o src/main.o
HEADERS = src/report.h src/arena.h src/lexer.h src/ast.h src/parser.h src/types.h src/checker.h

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
