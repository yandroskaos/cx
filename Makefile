CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2

OBJECTS = src/report.o src/arena.o src/lexer.o src/ast.o src/parser.o src/program.o src/types.o src/checker.o src/emitter.o src/runtime.o src/main.o
HEADERS = src/report.h src/arena.h src/lexer.h src/ast.h src/parser.h src/program.h src/types.h src/checker.h src/emitter.h

all: cx

cx: $(OBJECTS)
	$(CC) $(CFLAGS) -o $@ $(OBJECTS)

src/%.o: src/%.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

# runtime/cx.h, as a C string built into cx
src/runtime.c: runtime/cx.h runtime/embed.sh
	sh runtime/embed.sh runtime/cx.h > $@

test: all
	./test.sh

clean:
	rm -f src/*.o src/runtime.c cx cx.exe

.PHONY: all test clean
