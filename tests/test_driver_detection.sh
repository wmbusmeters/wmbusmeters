#!/bin/sh

. tests/include.sh

PROG="$1"

if [ "$PROG" = "" ]
then
    echo Please supply the binary to be tested as the first argument.
    exit 1
fi

TEST=testoutput
LOGFILE=$TEST/logfile

TESTNAME="Test detection of drivers for all telegrams"
TESTRESULT="ERROR"

mkdir -p $TEST
rm -f $LOGFILE

$PROG simulations/simulation_driver_detection.txt 2> $LOGFILE

if [ "$?" != "0" ]
then
    printERROR "$TESTNAME"
    exit 1
fi

# Every telegram in the simulation must have been reported with a driver.
NUM_TELEGRAMS=$(grep -c "^telegram=" simulations/simulation_driver_detection.txt)
NUM_DRIVERS=$(grep -c "driver:" $LOGFILE)
if [ "$NUM_DRIVERS" != "$NUM_TELEGRAMS" ]
then
    printERROR "$TESTNAME"
    echo "Expected $NUM_TELEGRAMS detected drivers but found $NUM_DRIVERS!"
    cat $LOGFILE
    exit 1
fi

RES=$(grep unknown $LOGFILE)

if [ ! -z "$RES"  ]
then
    printERROR "$TESTNAME"
    echo "Found unknown driver!"
    echo -----------------
    cat $LOGFILE
    echo -----------------
    exit 1
else
    printOK "$TESTNAME"
fi
