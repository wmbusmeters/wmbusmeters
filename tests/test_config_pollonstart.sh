#!/bin/sh

. tests/include.sh

PROG="$1"

if [ "$PROG" = "" ]
then
    echo Please supply the binary to be tested as the first argument.
    exit 1
fi

TEST=testoutput

rm -rf $TEST
mkdir -p $TEST

TESTNAME="Test pollonstart=false and pollonstart=true are accepted in meter files"
TESTRESULT="ERROR"

cat simulations/serial_aes.msg | grep '^{' | jq --sort-keys . | tr -d '#' > $TEST/test_expected.txt
cat simulations/serial_aes.msg | grep '^[CT]' | tr -d '#' > $TEST/test_input.txt

cat $TEST/test_input.txt | $PROG --useconfig=tests/config_pollonstart 2> $TEST/test_stderr.txt | jq --sort-keys . > $TEST/test_output.txt

cat $TEST/test_output.txt | sed 's/"timestamp": "....-..-..T..:..:..Z"/"timestamp": "1111-11-11T11:11:11Z"/' > $TEST/test_response.txt
diff $TEST/test_expected.txt $TEST/test_response.txt
if [ "$?" = "0" ]
then
    printOK "$TESTNAME"
    TESTRESULT="OK"
else
    printERROR "$TESTNAME"
    exit 1
fi

TESTNAME="Test pollonstart with an invalid value is rejected"
TESTRESULT="ERROR"

cat $TEST/test_input.txt | $PROG --useconfig=tests/config_pollonstart_bad > $TEST/test_bad_output.txt 2>&1
RC="$?"

if [ "$RC" = "0" ] || ! grep -q "Pollonstart must be true or false" $TEST/test_bad_output.txt
then
    printERROR "$TESTNAME"
    echo "Expected a non-zero exit and the message \"Pollonstart must be true or false\"."
    cat $TEST/test_bad_output.txt
    exit 1
fi

printOK "$TESTNAME"
TESTRESULT="OK"
