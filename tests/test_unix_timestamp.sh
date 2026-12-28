#!/bin/sh

. tests/include.sh

PROG="$1"

mkdir -p testoutput
TEST=testoutput

TESTNAME="Test unix timestamp in fields"
TESTRESULT="ERROR"

METERS="Votten aventieswm  61070071 A004EB23329A477F1DD2D7820B56EB3D"

cat simulations/simulation_unix_timestamp.txt | grep '^{' > $TEST/test_expected.txt

# The second can tick while wmbusmeters runs, so accept any second from before to after the run.
BEFORE=$(date +%s)
$PROG --format=fields --separator='*' --field_extra=extra_info --selectfields=total_m3,timestamp_ut,timestamp_utc,timestamp_lt,name,id,extra simulations/simulation_unix_timestamp.txt $METERS  > $TEST/test_output.txt 2> $TEST/test_stderr.txt

RC="$?"
AFTER=$(date +%s)

if [ "$RC" = "0" ]
then
    NOW=$(sed -n 's/^[^*]*\*\([0-9]*\)\*.*/\1/p' $TEST/test_output.txt | head -n 1)
    if [ -z "$NOW" ] || [ "$NOW" -lt "$BEFORE" ] || [ "$NOW" -gt "$AFTER" ]
    then
        echo "timestamp_ut $NOW is not within $BEFORE..$AFTER"
        NOW=$BEFORE
    fi
    cat simulations/simulation_unix_timestamp.txt | grep '^|' | sed 's/^|//' | sed "s/UT/${NOW}/" > $TEST/test_expected.txt
    cat $TEST/test_output.txt | \
        sed 's/[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9] [0-9][0-9]:[0-9][0-9].[0-9][0-9]/1111-11-11 11:11.11/g' | \
        sed 's/[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]T[0-9][0-9]:[0-9][0-9].[0-9][0-9]Z/1111-11-11T11:11.11Z/g' \
            > $TEST/test_responses.txt
    diff $TEST/test_expected.txt $TEST/test_responses.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        diff $TEST/test_expected.txt $TEST/test_responses.txt
        TESTRESULT="ERROR"
    fi
else
    printERROR "$TESTNAME"
    echo "wmbusmeters returned error code: $RC"
    cat $TEST/test_output.txt
    cat $TEST/test_stderr.txt
fi


if [ "$TESTRESULT" = "ERROR" ]
then
    printERROR "$TESTNAME"
    exit 1
fi
