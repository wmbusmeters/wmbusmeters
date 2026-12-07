#!/bin/sh

. tests/include.sh

PROG="$1"

rm -rf testoutput
mkdir -p testoutput
TEST=testoutput

TESTNAME="Test cmdline formulas --calculate_... "
TESTRESULT="ERROR"

$PROG --format=json \
      --calculate_sumtemp_c='min_external_temperature_last_month_c+min_flow_temperature_last_month_c' \
      --calculate_addtemp_c='min_external_temperature_last_month_c + 1100 c' \
      --calculate_external_temperature_f='min_external_temperature_last_month_c' \
      23442D2C998734761B168D2087D19EAD217F1779EDA86AB6_710008190000081900007F13 \
      MyTapWater multical21 76348799 "" \
      | jq --sort-keys . > $TEST/test_output.txt

cat <<EOF | jq --sort-keys . > $TEST/test_expected.txt
{"_":"telegram","media":"cold water","driver":"kamwater","name":"MyTapWater","id":"76348799","addtemp_c":1119,"min_external_temperature_last_month_c":19,"external_temperature_f":66.2,"sumtemp_c":146,"min_flow_temperature_last_month_c": 127,"target_m3":6.408,"total_m3":6.408,"current_status":"DRY","current_status_deprecated_by": "status, update before 2026-12-01","status":"DRY","time_bursting":"","time_dry":"22-31 days","time_leaking":"","time_reversed":"","timestamp":"1111-11-11T11:11:11Z"}
EOF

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

TESTNAME="Test bitwise XOR (^) formula operator"
TESTRESULT="ERROR"

$PROG --format=fields --selectfields=xor_counter \
      --calculate_xor_counter='19 counter ^ 127 counter' \
      23442D2C998734761B168D2087D19EAD217F1779EDA86AB6_710008190000081900007F13 \
      MyTapWater multical21 76348799 "" \
      > $TEST/test_output.txt 2>&1

cat <<EOF > $TEST/test_expected.txt
108
EOF

if [ "$?" = "0" ]
then
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; fi

TESTNAME="Test meter config formulas calculate_... "
TESTRESULT="ERROR"

$PROG --useconfig=tests/config13 --overridedevice=simulations/simulation_formulas.txt \
      > $TEST/test_output.txt

cat > $TEST/test_expected.txt <<EOF
6.408;6.463;69
EOF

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
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME";  exit 1; fi
