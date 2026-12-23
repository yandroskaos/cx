#!/bin/sh
# Tests, named after what they cover.
# Lexer: tests/lexer, with cx --tokens. Parser: tests/parser, with cx --tree. Checker: tests/checker, with cx --check.
cd "$(dirname "$0")"
pass=0; fail=0
out_file=$(mktemp)
error_file=$(mktemp)
# run DIRECTORY MODE EXTENSION: each DIRECTORY/NAME.cx must print NAME.EXTENSION with cx MODE, or, with a
# NAME.error instead, fail (exit code 1) with that message on stderr
run() {
    for f in "$1"/*.cx; do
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
run tests/lexer --tokens tokens
run tests/parser --tree tree
run tests/checker --check tree
rm -f "$out_file" "$error_file"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
