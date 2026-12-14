#!/bin/sh

# A bad driver file makes driver_dynamic.cc throw from inside an xmq foreach
# callback. The exception must reach the C++ caller without unwinding through
# the C code of xmq, and the driver doc (owned by DriverInfo and shared by all
# meters of the driver) must not be freed by the error handling.

. tests/include.sh

PROG="$1"
TEST=testoutput
mkdir -p $TEST

RC=0
TELEGRAM=2A442D2C998734761B168D2091D37CAC21576C78_02FF207100041308190000441308190000615B7F616713

# Fail on a crash or on a memory safety error from asan or Fil-C.
checkNoCrash() {
    if [ "$1" -ge 128 ] || grep -qa "use-after-free\|double-free\|heap-buffer-overflow\|SEGV\|LeakSanitizer\|filc safety error" $TEST/test_output.txt
    then
        printERROR "$TESTNAME"
        echo "wmbusmeters crashed (exit code $1) or hit a memory safety error:"
        cat $TEST/test_output.txt
        exit 1
    fi
}

########################################################################
TESTNAME="Test a field that fails construction does not break other meters of the same driver"

cat > $TEST/driver.xmq <<EOF
driver {
    name           = brokenfield
    meter_type     = WaterMeter
    default_fields = name,id,timestamp
    detect {
        mvt = KAM,1b,16
    }
    fields {
        field {
            name = broken
            info = 'deliberately missing quantity, throws during construction'
            match { difvifkey = 02FF20 }
        }
    }
}
EOF

# Two meters are needed, the second one reads the shared driver doc.
cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"cold water","driver":"brokenfield","name":"Meter1","id":"76348799","timestamp":"1111-11-11T11:11:11Z"}
{"_":"telegram","media":"cold water","driver":"brokenfield","name":"Meter2","id":"76348799","timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --format=json $TELEGRAM \
      Meter1 $TEST/driver.xmq 76348799 NOKEY \
      Meter2 $TEST/driver.xmq "*" NOKEY > $TEST/test_output.txt 2>&1
checkNoCrash $?

grep -a '^{' $TEST/test_output.txt | sed 's/"timestamp":"....-..-..T..:..:..Z"/"timestamp":"1111-11-11T11:11:11Z"/' > $TEST/test_response.txt

if diff $TEST/test_expected.txt $TEST/test_response.txt
then
    printOK "$TESTNAME"
else
    printERROR "$TESTNAME"
    echo "Expected both meters to still produce output (without the broken field):"
    cat $TEST/test_output.txt
    RC=1
fi

########################################################################
TESTNAME="Test a driver that fails loading after its doc is stored in the driver info"

# Without detect triplets the load fails after DriverInfo has taken the doc.
cat > $TEST/driver.xmq <<EOF
driver {
    name           = nodetect
    meter_type     = WaterMeter
    default_fields = name,id,timestamp
    fields {
        field {
            name     = total
            quantity = Volume
            match { measurement_type = Instantaneous vif_range = Volume }
        }
    }
}
EOF

$PROG --format=json $TELEGRAM Meter1 $TEST/driver.xmq 76348799 NOKEY > $TEST/test_output.txt 2>&1
checkNoCrash $?

if grep -q "cannot find any detection triplets" $TEST/test_output.txt
then
    printOK "$TESTNAME"
else
    printERROR "$TESTNAME"
    echo "Expected the missing detection triplets to be reported:"
    cat $TEST/test_output.txt
    RC=1
fi

exit $RC
