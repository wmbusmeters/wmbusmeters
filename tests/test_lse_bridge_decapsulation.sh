#!/bin/sh

. tests/include.sh

PROG="$1"
TEST=testoutput
mkdir -p $TEST

TESTNAME="Test LSE bridge decapsulation of relayed inner telegrams"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOF
No meters configured. Printing id:s of all telegrams heard!
Received telegram from: 00406057
          manufacturer: (LSE) Landis Staefa electronic (0xb265)
                  type: Unknown (0xdb)
                   ver: 0xf0
                driver: lse_bridge
Received telegram from: 88441603
          manufacturer: (LSE) Landis Staefa electronic (0x3265)
                  type: Heat Cost Allocator (0x08)
                   ver: 0x34
                device: lse_bridge 00406057.M=LSE.V=f0.T=db
                  rssi: 0 dBm
                driver: qcaloric
EOF

$PROG simulations/simulation_lse_bridge.txt > $TEST/test_output.txt 2>&1

if [ "$?" = "0" ]
then
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" = "0" ]
    then
        # Verify that --logtelegrams logs both the outer and the inner telegram, once each,
        # when a configured meter handles the inner telegram (without configuring the bridge itself).
        $PROG --logtelegrams simulations/simulation_lse_bridge.txt hca qcaloric 88441603 NOKEY > $TEST/test_log_output.txt 2>&1
        if [ "$?" = "0" ]
        then
            TG_COUNT=$(grep -c '^telegram=|' $TEST/test_log_output.txt)
            if [ "$TG_COUNT" = "2" ]
            then
                cp $TEST/test_log_output.txt $TEST/simulation_lse_replay.txt
                # The replay extracts the inner telegram from the outer telegram, the logged inner telegram
                # is then dropped as a duplicate.
                $PROG $TEST/simulation_lse_replay.txt hca qcaloric 88441603 NOKEY > $TEST/test_replay_output.txt 2>&1
                REPLAY_COUNT=$(grep -c '^hca	88441603	291 hca' $TEST/test_replay_output.txt)
                if [ "$REPLAY_COUNT" = "1" ]
                then
                    # Generic check: outer LSE bridge (mfct 65b2, generic id 01020304) carrying a non-LSE
                    # inner telegram (C=0x46, mfct SON EE4D) must be decapsulated and decoded.
                    GENERIC_BRIDGE="C0C465B204030201F0DBA28311004259C700AF46EE4D2827282716087A80000000046D040A9F2A036E000000426CE1F7436E000000525900008288016C61258388016E0000008D8801EE1E3533FE00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000005FF2D0000803F8520FF2D0000803F0259AD0A0265D8041259AD0A8310FD3100000082106C01018110FD610082206C9F2A0BFD0F01030102FF2C000002FD66AC08"
                    $PROG --debug "$GENERIC_BRIDGE" MyHeatCoster sontex868 27282728 NOKEY > $TEST/test_generic.txt 2>&1
                    if grep -q "lse_bridge 01020304.M=LSE.V=f0.T=db: extracting inner telegram id 27282728" $TEST/test_generic.txt && grep -q "^MyHeatCoster	27282728	" $TEST/test_generic.txt
                    then
                        # Explicitly configured bridge meter + inner meter should both work.
                        $PROG simulations/simulation_lse_bridge.txt mybridge lse_bridge 00406057 NOKEY hca qcaloric 88441603 NOKEY > $TEST/test_explicit.txt 2>&1
                        if grep -q "^mybridge	00406057	" $TEST/test_explicit.txt && grep -q "^hca	88441603	291 hca" $TEST/test_explicit.txt
                        then
                            # Negative check: non-LSE c-field 0xc4 frame must not be decapsulated as an LSE bridge.
                            NON_LSE="43C4010204030201F0DBA28311004259C700314465320316448834087A1C0000000B6E9102004B6E831300426C3F3C326CFFFF046D1A155A3982046C5F388B046E910200"
                            $PROG --debug "$NON_LSE" > $TEST/test_non_lse.txt 2>&1
                            # Negative check: nested c-field 0xc4 inside an LSE bridge must not be decapsulated.
                            NESTED_C4="43C465B204030201F0DBA28311004259C70031C465320316448834087A1C0000000B6E9102004B6E831300426C3F3C326CFFFF046D1A155A3982046C5F388B046E910200"
                            $PROG --debug "$NESTED_C4" > $TEST/test_nested.txt 2>&1
                            if ! grep -q "extracting inner telegram" $TEST/test_non_lse.txt && grep -q "driver: unknown!" $TEST/test_non_lse.txt && ! grep -q "extracting inner telegram" $TEST/test_nested.txt
                            then
                                # A configured bridge remembers its field values. The second telegram is from the same bridge
                                # but does not match the ixml grammar (c-field 0x44), so it has no inner telegram.
                                # The inner telegram of the first telegram must not be extracted again.
                                grep '^telegram=|43C465B257604000' simulations/simulation_lse_bridge.txt > $TEST/simulation_lse_stale.txt
                                sed 's/|43C4/|4344/' $TEST/simulation_lse_stale.txt > $TEST/stale_second.txt
                                cat $TEST/stale_second.txt >> $TEST/simulation_lse_stale.txt
                                $PROG --ignoreduplicates=false $TEST/simulation_lse_stale.txt mybridge lse_bridge 00406057 NOKEY hca qcaloric 88441603 NOKEY > $TEST/test_stale.txt 2>&1
                                BRIDGE_COUNT=$(grep -c '^mybridge	00406057	' $TEST/test_stale.txt)
                                STALE_COUNT=$(grep -c '^hca	88441603	291 hca' $TEST/test_stale.txt)
                                if [ "$BRIDGE_COUNT" = "2" ] && [ "$STALE_COUNT" = "1" ]
                                then
                                    TESTRESULT="OK"
                                else
                                    echo "Expected 2 bridge readings and 1 inner reading, got $BRIDGE_COUNT and $STALE_COUNT:"
                                    cat $TEST/test_stale.txt
                                fi
                            else
                                echo "Unexpected LSE bridge decapsulation for negative test cases:"
                                cat $TEST/test_non_lse.txt
                                cat $TEST/test_nested.txt
                            fi
                        else
                            echo "Failed explicit bridge + inner meter test:"
                            cat $TEST/test_explicit.txt
                        fi
                    else
                        echo "Failed generic non-LSE inner telegram decapsulation:"
                        cat $TEST/test_generic.txt
                    fi
                else
                    echo "Expected 1 replayed reading, got $REPLAY_COUNT:"
                    cat $TEST/test_replay_output.txt
                fi
            else
                echo "Expected 2 logged telegrams, got $TG_COUNT:"
                cat $TEST/test_log_output.txt
            fi
        else
            echo "wmbusmeters --logtelegrams returned error code: $?"
            cat $TEST/test_log_output.txt
        fi
    fi
else
    echo "wmbusmeters returned error code: $?"
    cat $TEST/test_output.txt
fi

if [ "$TESTRESULT" = "ERROR" ]; then printERROR "$TESTNAME"; exit 1; else printOK "$TESTNAME"; fi
