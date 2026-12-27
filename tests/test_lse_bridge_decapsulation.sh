#!/bin/sh

. tests/include.sh

PROG="$1"
TEST=testoutput
mkdir -p $TEST

TESTNAME="Test LSE bridge decapsulation of relayed inner telegrams"
TESTRESULT="ERROR"

cat > $TEST/test_expected.txt <<EOF
No meters configured. Printing id:s of all telegrams heard!
(wmbus) LSE bridge 00406057: decapsulating inner telegram id 88441603 (50 bytes).
Received telegram from: 88441603
          manufacturer: (LSE) Landis Staefa electronic (0x3265)
                  type: Heat Cost Allocator (0x08)
                   ver: 0x34
                driver: qcaloric
(wmbus) LSE bridge inner telegram was not handled.
(wmbus) LSE bridge 00a0316a: decapsulating inner telegram id 08244195 (59 bytes).
Received telegram from: 08244195
          manufacturer: (LSE) Landis Staefa electronic (0xb265)
                  type: Water meter (0x07)
                   ver: 0x51
                driver: unknown!
(wmbus) LSE bridge inner telegram was not handled.
EOF

$PROG simulations/simulation_lse_bridge.txt > $TEST/test_output.txt 2>&1

if [ "$?" = "0" ]
then
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" = "0" ]
    then
        # Verify --logtelegrams does not log the decapsulated inner telegram twice
        # when a configured meter handles it, while still preserving unmatched
        # inner telegrams for discovery/replay.
        $PROG --logtelegrams simulations/simulation_lse_bridge.txt hca qcaloric 88441603 NOKEY > $TEST/test_log_output.txt 2>&1
        if [ "$?" = "0" ]
        then
            TG_COUNT=$(grep -c '^telegram=|' $TEST/test_log_output.txt)
            if [ "$TG_COUNT" = "2" ]
            then
                cp $TEST/test_log_output.txt $TEST/simulation_lse_replay.txt
                $PROG --ignoreduplicates=false $TEST/simulation_lse_replay.txt hca qcaloric 88441603 NOKEY > $TEST/test_replay_output.txt 2>&1
                REPLAY_COUNT=$(grep -c '^hca	88441603	291 hca' $TEST/test_replay_output.txt)
                if [ "$REPLAY_COUNT" = "1" ]
                then
                    # Negative check: non-LSE c-field 0xc4 frame must not be decapsulated as an LSE bridge.
                    NON_LSE="43C4010257604000F0DBA28311004259C700314465320316448834087A1C0000000B6E9102004B6E831300426C3F3C326CFFFF046D1A155A3982046C5F388B046E910200"
                    $PROG "$NON_LSE" > $TEST/test_non_lse.txt 2>&1
                    if ! grep -q "LSE bridge" $TEST/test_non_lse.txt && grep -q "driver: unknown!" $TEST/test_non_lse.txt
                    then
                        TESTRESULT="OK"
                    else
                        echo "Unexpected LSE bridge decapsulation for non-LSE frame:"
                        cat $TEST/test_non_lse.txt
                    fi
                else
                    echo "Expected 1 replayed reading, got $REPLAY_COUNT:"
                    cat $TEST/test_replay_output.txt
                fi
            else
                echo "Expected 2 logged telegrams (1 matched + 1 unmatched), got $TG_COUNT:"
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
