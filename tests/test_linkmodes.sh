#!/bin/sh

. tests/include.sh

PROG="$1"

rm -rf testoutput
mkdir -p testoutput

TEST=testoutput

TESTNAME="Test that listen to t1+c1 works with meters transmitting using t1+c1"
TESTRESULT="ERROR"

cat simulations/simulation_t1_and_c1.txt | grep '^{' > $TEST/test_expected.txt

$PROG --format=json --listento=c1,t1 simulations/simulation_t1_and_c1.txt \
      MyTapWater multical21:c1 76348799 "" \
      MyWarmWater supercom587:t1 12345678 "" \
      > $TEST/test_output.txt


if [ "$?" = "0" ]
then
    cat $TEST/test_output.txt | sed 's/"timestamp":"....-..-..T..:..:..Z"/"timestamp":"1111-11-11T11:11:11Z"/' > $TEST/test_responses.txt
    diff $TEST/test_expected.txt $TEST/test_responses.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        diff $TEST/test_expected.txt $TEST/test_responses.txt
        exit 1
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; fi
