#!/bin/sh

. tests/include.sh

PROG="$1"

mkdir -p testoutput

TEST=testoutput

####################################################
TESTNAME="Test duplicates are ignored"
TESTRESULT="ERROR"

cat > $TEST/test_expected_unsorted.txt <<EOF
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
EOF

jq --sort-keys . $TEST/test_expected_unsorted.txt > $TEST/test_expected.txt

$PROG --format=json --ignoreduplicates simulations/simulation_duplicates.txt \
          Rummet lansensm 01000273 "" \
    | grep Rummet | jq --sort-keys . > $TEST/test_output.txt

if [ "$?" = "0" ]
then
    cat $TEST/test_output.txt | sed 's/"timestamp": "....-..-..T..:..:..Z"/"timestamp": "1111-11-11T11:11:11Z"/' > $TEST/test_responses.txt
    diff $TEST/test_expected.txt $TEST/test_responses.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        if [ "$USE_MELD" = "true" ]
        then
            meld $TEST/test_expected.txt $TEST/test_responses.txt
        fi
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; fi

####################################################
TESTNAME="Test duplicates are left alone"
TESTRESULT="ERROR"

cat > $TEST/test_expected_unsorted.txt <<EOF
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
{"_":"telegram","media":"smoke detector","driver":"lansensm","name":"Rummet","id":"01000273","status":"OK","async_msg_id_counter":588,"minutes_since_last_manual_test_counter":30022,"timestamp":"1111-11-11T11:11:11Z"}
EOF

jq --sort-keys .  $TEST/test_expected_unsorted.txt > $TEST/test_expected.txt

$PROG --format=json --ignoreduplicates=false simulations/simulation_duplicates.txt \
          Rummet lansensm 01000273 "" \
    | grep Rummet | jq --sort-keys . > $TEST/test_output.txt

if [ "$?" = "0" ]
then
    cat $TEST/test_output.txt | sed 's/"timestamp": "....-..-..T..:..:..Z"/"timestamp": "1111-11-11T11:11:11Z"/' > $TEST/test_responses.txt
    diff $TEST/test_expected.txt $TEST/test_responses.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        if [ "$USE_MELD" = "true" ]
        then
            meld $TEST/test_expected.txt $TEST/test_responses.txt
        fi
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; fi

####################################################
TESTNAME="Test duplicates are accepted again after the time limit"
TESTRESULT="ERROR"

# The second telegram arrives within the time limit and is dropped, the third arrives after the time limit.
TELEGRAM="2E44333073020001031A7AC40020052F2F02FD971D000004FD084C02000004FD3A467500002F2F2F2F2F2F2F2F2F2F"
cat > $TEST/simulation_duplicates_time_limit.txt <<EOF
telegram=|$TELEGRAM|+0
telegram=|$TELEGRAM|+1
telegram=|$TELEGRAM|+5
EOF

COUNT=$($PROG --format=json --ignoreduplicatestimelimit=4s $TEST/simulation_duplicates_time_limit.txt \
          Rummet lansensm 01000273 "" | grep -c Rummet)
COUNT_DEFAULT=$($PROG --format=json $TEST/simulation_duplicates_time_limit.txt \
          Rummet lansensm 01000273 "" | grep -c Rummet)

if [ "$COUNT" = "2" ] && [ "$COUNT_DEFAULT" = "1" ]
then
    if $PROG --ignoreduplicatestimelimit=0 $TEST/simulation_duplicates_time_limit.txt > $TEST/test_output.txt 2>&1
    then
        echo "Expected the time limit 0 to be refused."
    else
        TESTRESULT="OK"
    fi
else
    echo "Expected 2 telegrams with the time limit 4s and 1 with the default, got $COUNT and $COUNT_DEFAULT"
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; else printOK "$TESTNAME"; fi
