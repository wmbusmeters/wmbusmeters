#!/bin/sh

. tests/include.sh

PROG="$1"
TEST=testoutput
mkdir -p $TEST
RC=0

performCheck() {
if [ "$?" = "0" ]
then
    cat $TEST/test_output.txt | sed 's/"timestamp":"....-..-..T..:..:..Z"/"timestamp":"1111-11-11T11:11:11Z"/' > $TEST/test_response.txt
    diff $TEST/test_expected.txt $TEST/test_response.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        RC=1
        if [ "$USE_MELD" = "true" ]
        then
            meld $TEST/test_expected.txt $TEST/test_response.txt
        fi
    fi
else
    printERROR "$TESTNAME $0"
    RC=1
    echo "wmbusmeters returned error code: $?"
    cat $TEST/test_output.txt
fi
}

########################################################################################################################
########################################################################################################################
########################################################################################################################

TESTNAME="Test loadable driver 1"
TESTRESULT="ERROR"
cat > $TEST/driver.xmq <<EOF
driver {
    name           = iporl
    meter_type     = WaterMeter
    default_fields = name,id,total_m3,max_flow_m3h,timestamp
    detect {
        mvt = SEN,99,07
    }
    fields {
        field {
            name     = totalitator
            quantity = Volume
            match {
                measurement_type = Instantaneous
                vif_range        = Volume
            }
            about {
                en = 'The total water consumption recorded by this meter.'
            }
        }
        field {
            name     = max_flowwor
            quantity = Flow
            match {
                measurement_type = Instantaneous
                vif_range        = VolumeFlow
            }
            about {
                en = 'The maximum flow recorded during previous period.'
            }
        }
    }
}
EOF

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"iporl","name":"Hej","id":"33225544","max_flowwor_m3h":0,"totalitator_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej $TEST/driver.xmq 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test loadable driver wildcard mvt"
TESTRESULT="ERROR"
cat > $TEST/driver.xmq <<EOF
driver {
    name           = iporlwild
    meter_type     = WaterMeter
    default_fields = name,id,total_m3,timestamp
    detect {
        mvt = SEN,*,07
    }
    fields {
        field {
            name     = totalitator
            quantity = Volume
            match {
                measurement_type = Instantaneous
                vif_range        = Volume
            }
            about {
                en = 'The total water consumption recorded by this meter.'
            }
        }
    }
}
EOF

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"iporlwild","name":"Hej","id":"33225544","totalitator_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej $TEST/driver.xmq 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test loadable drivers with the same mvt"
TESTRESULT="ERROR"
for NAME in iporlone iporltwo
do
cat > $TEST/$NAME.xmq <<EOF
driver {
    name           = $NAME
    meter_type     = WaterMeter
    default_fields = name,id,total_m3,timestamp
    detect {
        mvt = SEN,99,07
    }
    fields {
        field {
            name     = total
            quantity = Volume
            match {
                measurement_type = Instantaneous
                vif_range        = Volume
            }
        }
    }
}
EOF
done

# The second driver does not get the mvt, so auto detect picks the first driver.
cat > $TEST/test_expected.txt <<EOF
(driver) driver iporltwo ($TEST/iporltwo.xmq) fails to register mvt=SEN,99,07 for auto detect since driver iporlone ($TEST/iporlone.xmq) has already taken it.
{"_":"telegram","media":"water","driver":"iporlone","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/iporlone.xmq --driver=$TEST/iporltwo.xmq --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test loadable driver without its taken mvt can still be selected by name"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOF
(driver) driver iporltwo ($TEST/iporltwo.xmq) fails to register mvt=SEN,99,07 for auto detect since driver iporlone ($TEST/iporlone.xmq) has already taken it.
(meter) Hej: meter detection did not match the selected driver iporltwo! correct driver is: iporlone
(meter) Not printing this warning again for id: 33225544 mfct: (SEN) Sensus Metering Systems, Germany (0x4cae) type: Water meter (0x07) ver: 0x99
{"_":"telegram","media":"water","driver":"iporltwo","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/iporlone.xmq --driver=$TEST/iporltwo.xmq --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej iporltwo 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

# Write a minimal water meter driver: name mvt
writeDriver() {
cat > $TEST/$1.xmq <<EOF
driver {
    name           = $1
    meter_type     = WaterMeter
    default_fields = name,id,total_m3,timestamp
    detect {
        mvt = $2
    }
    fields {
        field {
            name     = total
            quantity = Volume
            match {
                measurement_type = Instantaneous
                vif_range        = Volume
            }
        }
    }
}
EOF
}

TESTNAME="Test auto detect prefers the dll mvt over the tpl mvt"
TESTRESULT="ERROR"

# The telegram has the dll mvt SEN,99,07 and the long tpl header mvt SEN,98,07.
writeDriver zdll SEN,99,07
writeDriver atpl SEN,98,07

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"zdll","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/atpl.xmq --driver=$TEST/zdll.xmq --format=json 2044AE4C4455223399077244552233AE4C980755000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test auto detect uses the tpl mvt when no driver matches the dll mvt"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"atpl","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/atpl.xmq --format=json 2044AE4C4455223399077244552233AE4C980755000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test auto detect prefers an exact mvt over a wildcard mvt"
TESTRESULT="ERROR"

# Both drivers match the dll mvt SEN,99,07, awild through a wildcard. They do not conflict,
# whatever the load order, and the exact mvt wins although awild is first alphabetically.
writeDriver bexact SEN,99,07
writeDriver awild SEN,*,07

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"bexact","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/bexact.xmq --driver=$TEST/awild.xmq --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test auto detect prefers an exact mvt over a wildcard mvt, wildcard loaded first"
TESTRESULT="ERROR"

$PROG --driver=$TEST/awild.xmq --driver=$TEST/bexact.xmq --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test auto detect uses the wildcard mvt for other versions"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"awild","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/awild.xmq --driver=$TEST/bexact.xmq --format=json 1844AE4C4455223398077A55000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test auto detect picks the first driver alphabetically on the same level"
TESTRESULT="ERROR"

# Both drivers match the dll mvt SEN,99,07 through one wildcard each.
writeDriver dwild SEN,99,*
writeDriver cwild SEN,*,07

cat > $TEST/test_expected.txt <<EOF
{"_":"telegram","media":"water","driver":"cwild","name":"Hej","id":"33225544","total_m3":123.529,"timestamp":"1111-11-11T11:11:11Z"}
EOF

$PROG --driver=$TEST/dwild.xmq --driver=$TEST/cwild.xmq --format=json 1844AE4C4455223399077A55000000_041389E20100023B0000 Hej auto 33225544 NOKEY > $TEST/test_output.txt 2>&1

performCheck

TESTNAME="Test an exact mvt overrides the builtin wildcard driver izarv2 only for that version"
TESTRESULT="ERROR"

# izarv2 detects SAP,*,15. A loaded driver with SAP,99,15 takes that version only.
writeDriver sapexact SAP,99,15

cat > $TEST/test_expected.txt <<EOF
driver: sapexact izarv2
driver: izarv2
EOF

$PROG --driver=$TEST/sapexact.xmq 1844304C4455223399157A55000000_041389E20100023B0000 2>&1 | grep driver: | tr -s ' ' | sed 's/^ //' > $TEST/test_output.txt
$PROG --driver=$TEST/sapexact.xmq 1844304C4455223377157A55000000_041389E20100023B0000 2>&1 | grep driver: | tr -s ' ' | sed 's/^ //' >> $TEST/test_output.txt

performCheck

exit $RC
