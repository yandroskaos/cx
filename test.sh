#!/bin/sh
# Tests, named after what they cover.
# Lexer: tests/lexer, with cx --tokens. Parser: tests/parser, with cx --tree. Checker: tests/checker, with cx --check.
# Modules: tests/modules/NAME/main.cx, a program of several files, with cx --check (main.tree, or main.error),
# and cx --c where there's a main.c.
# Emitter: tests/emitter, with cx --c (and gcc must take the C). Programs: tests/programs, built and run.
cd "$(dirname "$0")"
pass=0; fail=0
out_file=$(mktemp)
error_file=$(mktemp)
# run FILES MODE EXTENSION: each NAME.cx of FILES must print NAME.EXTENSION with cx MODE, or, with a
# NAME.error instead, fail (exit code 1) with that message on stderr
run() {
    for f in $1; do
        base=${f%.cx}
        ./cx "$2" "$f" > "$out_file" 2> "$error_file"; status=$?
        if [ -f "$base.error" ]; then
            if [ "$status" -eq 1 ] && [ "$(tr -d '\r' < "$error_file")" = "$(tr -d '\r' < "$base.error")" ]; then
                pass=$((pass+1))
            else
                echo "FAIL $f"; sed 's/^/    /' "$error_file"; fail=$((fail+1))
            fi
        else
            if [ "$status" -eq 0 ] && [ "$(tr -d '\r' < "$out_file")" = "$(tr -d '\r' < "$base.$3")" ]; then
                pass=$((pass+1))
            else
                echo "FAIL $f"; sed 's/^/    /' "$error_file"; diff "$out_file" "$base.$3" | head -10 | sed 's/^/    /'; fail=$((fail+1))
            fi
        fi
    done
}
run "tests/lexer/*.cx" --tokens tokens
run "tests/parser/*.cx" --tree tree
run "tests/checker/*.cx" --check tree
run "tests/modules/*/main.cx" --check tree
run "$(ls tests/modules/*/main.c | sed 's/\.c$/.cx/')" --c c
run "tests/emitter/*.cx" --c c

# The emitter's expected C must compile, warnings as errors (unused names aside: the tests are fragments)
mkdir -p build/tests
cp runtime/cx.h build/tests/cx.h
for f in tests/emitter/*.c; do
    if gcc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable \
        -Wno-unused-parameter -Ibuild/tests -c -o build/tests/emitter.o "$f" 2> "$error_file"; then
        pass=$((pass+1))
    else
        echo "FAIL $f doesn't compile"; head -10 "$error_file" | sed 's/^/    /'; fail=$((fail+1))
    fi
done

# Each tests/programs/NAME.cx is built (warnings as errors) and run, with NAME.in as stdin if there is one: it
# must print NAME.out, or, with a NAME.fail instead, stop with that message on stderr; NAME.flags gives cx options
for f in tests/programs/*.cx; do
    base=${f%.cx}
    name=build/tests/$(basename "$base")
    input=/dev/null
    [ -f "$base.in" ] && input="$base.in"
    flags=""
    [ -f "$base.flags" ] && flags=$(cat "$base.flags")
    if ! ./cx $flags "$f" -o "$name.c" 2> "$error_file" || ! gcc -std=c11 -Wall -Wextra -Werror -O2 -DCX_COUNT_ALLOCATIONS -o "$name" "$name.c" 2>> "$error_file"; then
        echo "FAIL $f doesn't build"; head -10 "$error_file" | sed 's/^/    /'; fail=$((fail+1))
        continue
    fi
    "$name" < "$input" > "$out_file" 2> "$error_file"; status=$?
    if [ -f "$base.fail" ]; then
        if [ "$status" -ne 0 ] && [ "$(tr -d '\r' < "$error_file")" = "$(tr -d '\r' < "$base.fail")" ]; then
            pass=$((pass+1))
        else
            echo "FAIL $f (exit $status)"; sed 's/^/    /' "$error_file"; fail=$((fail+1))
        fi
    elif [ "$status" -eq 0 ] && [ "$(tr -d '\r' < "$out_file")" = "$(tr -d '\r' < "$base.out")" ]; then
        pass=$((pass+1))
    else
        echo "FAIL $f (exit $status)"; sed 's/^/    /' "$error_file"; tr -d '\r' < "$out_file" | diff - "$base.out" | head -10 | sed 's/^/    /'; fail=$((fail+1))
    fi
done
# Each tests/programs/NAME/main.cx is a program of several files: built into build/programs/NAME/, then run with
# each X.in of its folder as stdin, which must print X.out (or with nothing, printing main.out); an error-X.in
# must exit with 1. A folder with X.fun files runs each one instead, given as the argument (X.in, if there is one,
# as stdin): a program that reads a program.
for f in tests/programs/*/main.cx; do
    folder=$(dirname "$f")
    name=build/programs/$(basename "$folder")
    if ! ./cx "$f" -o "$name" 2> "$error_file" || ! gcc -std=c11 -Wall -Wextra -Werror -O2 -DCX_COUNT_ALLOCATIONS -o "$name/program" $(find "$name" -name '*.c') 2>> "$error_file"; then
        echo "FAIL $f doesn't build"; head -10 "$error_file" | sed 's/^/    /'; fail=$((fail+1))
        continue
    fi
    inputs=$(ls "$folder"/*.fun 2> /dev/null)
    [ -z "$inputs" ] && inputs=$(ls "$folder"/*.in 2> /dev/null)
    [ -z "$inputs" ] && inputs=/dev/null
    for input in $inputs; do
        stem="${input%.*}"
        expected="$stem.out"
        [ "$input" = /dev/null ] && expected="$folder/main.out"
        if [ "${input##*.}" = fun ]; then
            stdin=/dev/null
            [ -f "$stem.in" ] && stdin="$stem.in"
            "$name/program" "$input" < "$stdin" > "$out_file" 2> "$error_file"; status=$?
        else
            "$name/program" < "$input" > "$out_file" 2> "$error_file"; status=$?
        fi
        want=0
        case "$(basename "$input")" in error-*) want=1 ;; esac
        if [ "$status" -eq "$want" ] && [ "$(tr -d '\r' < "$out_file")" = "$(tr -d '\r' < "$expected")" ]; then
            pass=$((pass+1))
        else
            echo "FAIL $f with $input (exit $status)"; sed 's/^/    /' "$error_file"; tr -d '\r' < "$out_file" | diff - "$expected" | head -10 | sed 's/^/    /'; fail=$((fail+1))
        fi
    done
done
rm -f "$out_file" "$error_file"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
