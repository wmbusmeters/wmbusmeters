#!/bin/sh

. tests/include.sh

PROG="$1"

rm -rf testoutput
mkdir -p testoutput

TEST=testoutput

# A minomess telegram relayed by a wireless to wired M-Bus gateway, that adds its own rssi record 01FD71AA (-86 dBm).
GATEWAY=685F5F6808007220333615496A0116A20000000C1397750500026C513A82046C413A8C0413AADB00008D0493132C33FED0D200A6CD007EC8009CC10048BA00FAB3009BAD00D2A80028A2004F9B00F694009B8F00F9890048860002FD17000001FD71AAE616
# A kamheat telegram, the meter knows nothing about rssi.
WIRED=68464668084a72447744772d2c3404060000000406ce86000004ff073444020004ff08f8ce0100041411680300043b0f02000002593c19025da41104ff220000000004a5ff21c7d02700d916

performTest()
{
    TESTNAME="$1"
    echo "$2" | xxd -r -p > $TEST/telegram.bin
    DRIVER="$3"
    ID="$4"

    $PROG --format=json --exitafter=10s \
          --shell='echo "$METER_JSON" | jq -c "with_entries(select(.key | startswith(\"rssi\")))"; echo "METER ${METER_RSSI_DBM-unset}"' \
          --rawshell='echo "TELEGRAM ${TELEGRAM_RSSI_DBM-unset}"' \
          "BUS1=mbus:CMD(sleep 1; cat $TEST/telegram.bin; sleep 1)" \
          Water $DRIVER $ID NOKEY > $TEST/test_output.txt 2> $TEST/test_stderr.txt

    $PROG --format=fields --selectfields=id,rssi_dbm,device --exitafter=10s \
          "BUS1=mbus:CMD(sleep 1; cat $TEST/telegram.bin; sleep 1)" \
          Water $DRIVER $ID NOKEY >> $TEST/test_output.txt 2>> $TEST/test_stderr.txt

    if diff $TEST/test_expected.txt $TEST/test_output.txt
    then
        printOK "$TESTNAME"
    else
        cat $TEST/test_stderr.txt
        printERROR "$TESTNAME"
        exit 1
    fi
}

cat > $TEST/test_expected.txt <<EOF
{}
METER unset
TELEGRAM unset
77447744;null;BUS1
EOF
performTest "Test that a wired mbus telegram has no rssi" $WIRED kamheat 77447744

cat > $TEST/test_expected.txt <<EOF
{"rssi_dbm":-86}
METER -86
TELEGRAM unset
15363320;-86;BUS1
EOF
performTest "Test that the rssi from an mbus gateway is kept" $GATEWAY minomess 15363320
