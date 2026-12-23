#!/bin/sh
# Tests, named after what they cover.
# Lexer: tests/lexer/NAME.cx must print tests/lexer/NAME.tokens with cx --tokens; a test with NAME.error instead
# must fail (exit code 1) with that message on stderr.
cd "$(dirname "$0")"
pass=0; fail=0
out_file=$(mktemp)
error_file=$(mktemp)
for f in tests/lexer/*.cx; do
    base=${f%.cx}
    ./cx --tokens "$f" > "$out_file" 2> "$error_file"; status=$?
    if [ -f "$base.error" ]; then
        if [ "$status" -eq 1 ] && [ "$(tr -d '\r' < "$error_file")" = "$(tr -d '\r' < "$base.error")" ]; then
            pass=$((pass+1))
        else
            echo "FAIL $f"; sed 's/^/    /' "$error_file"; fail=$((fail+1))
        fi
    else
        if [ "$status" -eq 0 ] && [ "$(tr -d '\r' < "$out_file")" = "$(tr -d '\r' < "$base.tokens")" ]; then
            pass=$((pass+1))
        else
            echo "FAIL $f"; diff "$out_file" "$base.tokens" | head -10 | sed 's/^/    /'; fail=$((fail+1))
        fi
    fi
done
rm -f "$out_file" "$error_file"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
