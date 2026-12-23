#!/bin/sh
# runtime/cx.h as a C string: what cx writes next to the C it makes. Run by the Makefile: embed.sh IN > OUT
echo '// Made by the Makefile from runtime/cx.h: edit that file.'
echo '#include "emitter.h"'
echo 'char const runtime_header[] ='
sed -e 's/\r$//' -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/    "/' -e 's/$/\\n"/' "$1"
echo ';'
