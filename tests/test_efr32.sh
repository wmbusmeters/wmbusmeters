#!/bin/sh
# Copyright (C) 2026 Steven Cooreman (gpl-3.0-or-later)

. tests/include.sh

PROG="$1"

TEST=testoutput
mkdir -p $TEST

TESTNAME="Test efr32 dongle: set link modes, receive frame A and B with crcs"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOT
{"_":"telegram","media":"water","driver":"apator162","name":"ApWater","id":"88888888","meter_datetime":"2020-01-11 01:02","operating_time_d":386,"target_m3":4.848,"target_h1_m3":4.809,"target_h10_m3":0.043,"target_h11_m3":0.043,"target_h2_m3":4.461,"target_h3_m3":3.794,"target_h4_m3":2.549,"target_h5_m3":1.203,"target_h6_m3":0.109,"target_h7_m3":0.043,"target_h8_m3":0.043,"target_h9_m3":0.043,"total_m3":4.848,"timestamp":"1111-11-11T11:11:11Z","device":"efr32","rssi_dbm":-71}
{"_":"telegram","media":"cold water","driver":"kamwater","name":"MyTapWater","id":"76348799","min_external_temperature_last_month_c":19,"min_flow_temperature_last_month_c":127,"target_m3":6.408,"total_m3":6.408,"current_status":"DRY","current_status_deprecated_by":"status, update before 2026-12-01","status":"DRY","time_bursting":"","time_dry":"22-31 days","time_leaking":"","time_reversed":"","timestamp":"1111-11-11T11:11:11Z","device":"efr32","rssi_dbm":-62}
EOT

$PROG --format=json --exitafter=3s 'efr32:c1,t1:CMD(sh tests/efr32_dongle.sh)' \
      ApWater apator162 88888888 00000000000000000000000000000000 \
      MyTapWater multical21 76348799 NOKEY \
      > $TEST/test_output.txt 2> $TEST/test_stderr.txt

sed 's/"timestamp":"....-..-..T..:..:..Z"/"timestamp":"1111-11-11T11:11:11Z"/' $TEST/test_output.txt > $TEST/test_response.txt
if diff $TEST/test_expected.txt $TEST/test_response.txt \
   && grep -q 'efr32_dongle.sh link modes set' $TEST/test_stderr.txt \
   && grep -q '(efr32) crc error' $TEST/test_stderr.txt \
   && grep -q '(efr32) wrong length' $TEST/test_stderr.txt
then
    printOK "$TESTNAME"
    TESTRESULT="OK"
else
    cat $TEST/test_stderr.txt
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME"; exit 1; fi

TESTNAME="Test efr32 dongle: send telegrams"
TESTRESULT="ERROR"

# C M A CI of a SND_NKE to a made up meter.
NKE=40FFFF785634120107
# A long telegram: many blocks in frame format A, two in B.
LONG=40FFFF78563412010778000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F404142434445464748494A4B4C4D4E4F505152535455565758595A5B5C5D5E5F606162636465666768696A6B6C6D6E6F7071727374757677

cat > $TEST/test_expected.txt <<EOT
efr32_dongle.sh TX:C2:B:0B40FFFF785634120107B565
efr32_dongle.sh TX:T2:A:0940FFFF785634120107C243
efr32_dongle.sh TX:S2:A:0940FFFF785634120107C243
efr32_dongle.sh TX:C1:A:0940FFFF785634120107C243
efr32_dongle.sh TX:T1:A:0940FFFF785634120107C243
efr32_dongle.sh TX:S2:A:0940FFFF785634120107C243
efr32_dongle.sh TX:C2:B:8640FFFF78563412010778000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F404142434445464748494A4B4C4D4E4F505152535455565758595A5B5C5D5E5F606162636465666768696A6B6C6D6E6F707172251F7374757677CCCE
efr32_dongle.sh TX:C1:A:8240FFFF78563412010729C878000102030405060708090A0B0C0D0E266E0F101112131415161718191A1B1C1D1EA4181F202122232425262728292A2B2C2D2EA4BC2F303132333435363738393A3B3C3D3EAC973F404142434445464748494A4B4C4D4EA5F44F505152535455565758595A5B5C5D5EB5065F606162636465666768696A6B6C6D6EB5A26F70717273747576771C6E
EOT

# The last three must be refused by the driver: link mode, format and length.
$PROG --exitafter=10s 'OUT=efr32:c1,t1:CMD(sh tests/efr32_dongle.sh tx)' \
      send:c2:wmbus_c_field:OUT:$NKE \
      send:t2:wmbus_c_field:OUT:$NKE \
      send:s2:wmbus_c_field:OUT:$NKE \
      send:c1:wmbus_c_field:OUT:$NKE \
      send:t1:wmbus_c_field:OUT:$NKE \
      send:s1m:wmbus_c_field:OUT:$NKE \
      send:c2:wmbus_c_field:OUT:$LONG \
      send:c1:wmbus_c_field:OUT:$LONG \
      send:s1:wmbus_c_field:OUT:$NKE \
      send:t2:wmbus_ci_field:OUT:$NKE \
      send:t2:wmbus_c_field:OUT:40FFFF \
      > $TEST/test_output.txt 2> $TEST/test_stderr.txt

grep '^efr32_dongle.sh TX:' $TEST/test_stderr.txt > $TEST/test_response.txt
if diff $TEST/test_expected.txt $TEST/test_response.txt \
   && [ "$(grep -c '(efr32) telegram not sent, the duty cycle limit' $TEST/test_stderr.txt)" = "1" ] \
   && [ "$(grep -c '(efr32) cannot' $TEST/test_stderr.txt)" = "3" ] \
   && ! grep -q '(efr32) sending telegram failed' $TEST/test_stderr.txt
then
    printOK "$TESTNAME"
    TESTRESULT="OK"
else
    cat $TEST/test_output.txt $TEST/test_stderr.txt
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME"; exit 1; fi

TESTNAME="Test efr32 dongle: set link modes"
TESTRESULT="ERROR"

# s1m is received with the dongle's S1 setting. t2 cannot be listened to.
cat > $TEST/test_expected.txt <<EOT
c1,s1m efr32_dongle.sh MODES=C1,S1
s1m efr32_dongle.sh MODES=S1
any efr32_dongle.sh MODES=C1,T1,S1
EOT

: > $TEST/test_response.txt
: > $TEST/test_stderr.txt
for LMS in c1,s1m s1m c1,t2 any
do
    $PROG --exitafter=1s "efr32:$LMS:CMD(sh tests/efr32_dongle.sh modes)" \
          > $TEST/test_output.txt 2> $TEST/test_stderr_$LMS.txt
    grep '^efr32_dongle.sh MODES=' $TEST/test_stderr_$LMS.txt | sed "s/^/$LMS /" >> $TEST/test_response.txt
    cat $TEST/test_stderr_$LMS.txt >> $TEST/test_stderr.txt
done

if diff $TEST/test_expected.txt $TEST/test_response.txt \
   && grep -q '(efr32) listening to s1 together with c1/t1' $TEST/test_stderr_c1,s1m.txt \
   && ! grep -q '(efr32) listening to s1 together with c1/t1' $TEST/test_stderr_s1m.txt \
   && grep -q 'Desired link modes t2,c1 cannot be set' $TEST/test_stderr_c1,t2.txt
then
    printOK "$TESTNAME"
    TESTRESULT="OK"
else
    cat $TEST/test_stderr.txt
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME"; exit 1; fi
