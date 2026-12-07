#!/bin/sh

. tests/include.sh

PROG="$1"

mkdir -p testoutput

TEST=testoutput

TESTNAME="Test selected fields"
TESTRESULT="ERROR"

cat <<EOF > $TEST/test_expected.txt
76348799;Vatten;6408;6.408;null;127;260.6
76348799;Vatten;6408;6.408;null;127;260.6
EOF

$PROG --format=fields --separator=';' \
      --selectfields=id,name,total_l,total_m3,max_flow_last_month_m3h,min_flow_temperature_last_month_c,flow_temperature_f \
      --calculate_total_l=total_m3 --calculate_flow_temperature_f=min_flow_temperature_last_month_c \
      simulations/simulation_c1.txt Vatten multical21 76348799 "" \
      > $TEST/test_output.txt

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

if [ "$TESTRESULT" = "ERROR" ]
then
    printERROR "$TESTNAME"
    exit 1
fi
