#!/bin/sh

export PROG="$1"
export DRIVER="$2"
echo Testing $DRIVER

# xmq for-each --shell ignores the exit code of the shell command,
# so test_case.sh appends each failed test to this file instead.
export TEST_CASE_FAILURES=$(mktemp)
trap 'rm -f "$TEST_CASE_FAILURES"' EXIT

xmq $DRIVER for-each /driver/tests/test --shell='./test_case.sh "$PROG" "$DRIVER" "${args}" "${telegram}" "${json}" "${fields}" "${auto_detect}"'

if [ -s "$TEST_CASE_FAILURES" ]
then
    echo "Failed tests:"
    cat "$TEST_CASE_FAILURES"
    exit 1
fi
