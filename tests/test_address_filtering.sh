#!/bin/sh

. tests/include.sh

PROG="$1"

mkdir -p testoutput
TEST=testoutput

TESTNAME="Test address type filtering"
TESTRESULT="OK"

$PROG --format=fields simulations/simulation_qheat_bad.txt HEAT qheat '67911475.T=04' NOKEY > $TEST/test_output.txt 2>&1

cat $TEST/test_output.txt | sed 's/[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9] [0-9][0-9]:[0-9][0-9].[0-9][0-9]$/1111-11-11 11:11.11/' > $TEST/test_responses.txt

cat > $TEST/test_expected.txt <<EOF
(meter) HEAT: meter detection did not match the selected driver qheat! correct driver is: qheatv2
(meter) Not printing this warning again for id: 67911475 mfct: (QDS) Qundis, Germany (0x4493) type: Radio converter (meter side) (0x37) ver: 0x46
HEAT;67911475;49;2024-01-31;11;1111-11-11 11:11.11
EOF

if ! diff $TEST/test_expected.txt $TEST/test_responses.txt
then
    if [ "$USE_MELD" = "true" ]
    then
        meld $TEST/test_expected.txt $TEST/test_responses.txt
    fi
    printERROR "$TESTNAME"
else
    printOK "$TESTNAME"
fi
