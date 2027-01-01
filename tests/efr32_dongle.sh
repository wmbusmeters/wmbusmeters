#!/bin/sh
# Copyright (C) 2026 Steven Cooreman (gpl-3.0-or-later)
#
# Simulates a wmbus-efr32 dongle (protocol version 2) so that the efr32
# driver can be tested without hardware. Answers ID? and MODES=, then
# sends received frames as RX: lines (frame CRCs included), mixed with
# a log line, a 9 byte telegram without CI field, a line with a
# broken CRC and a line with a lost block, which must all be skipped.
#
# With the argument tx it sends no frames. Instead it logs TX: commands on
# stderr and answers them: T2 has used up its duty cycle, the rest is sent.
# With the argument modes it sends no frames and logs other MODES= commands.
printf '#wmbus-efr32 build=test board=test\n'
while IFS= read -r line
do
    case "$line" in
        'ID?') printf 'ID:wmbus-efr32:2:test:test:test:0011223344556677\n' ;;
        'MODES=C1,T1') printf 'OK\n'; [ "$1" = tx ] || break ;;
        MODES=*) printf 'efr32_dongle.sh %s\n' "$line" >&2; printf 'OK\n' ;;
        TX:T2:*) printf 'efr32_dongle.sh %s\n' "$line" >&2; printf 'TX:ERR:DUTY\n' ;;
        TX:*) printf 'efr32_dongle.sh %s\n' "$line" >&2; printf 'TX:OK:1234\n' ;;
        *) printf 'ERR:UNKNOWN\n' ;;
    esac
done
[ "$1" = tx ] || [ "$1" = modes ] && exit 0
printf 'efr32_dongle.sh link modes set\n' >&2
# Send the frames immediately, a telegram received while wmbusmeters finishes its setup must not be lost.
# T1 frame A, apator162 88888888 (from tests/rtlwmbus_water.sh).
printf 'RX:1000:-71:T:A:6E44010688888888050729827A85006085BC2630713819512EB4CD87CB05FBA554FB43F67CF9654A68EE8E19408896BF160DF752E716238292E8AF1AC2098620CE712EE561D743602466915E42F1105D9C67CD9082A54504E4F099E65A7656B930C73A30F94E775122D2FDF074B5035CFAA7E0050BF302612FAAE03A77989B\n'
printf '#a log line\n'
# C1 frame A with L=9: an access demand without CI field.
printf 'RX:2000:-90:C:A:0947372C8049715442161E96\n'
# A frame with a broken CRC.
printf 'RX:3000:-80:C:B:2C442D2C998734761B168D2091D37CAC21576C7802FF207100041308190000441308190000615B7F616713FD66\n'
# The first frame again, without its second block. All remaining CRCs are ok.
printf 'RX:3500:-71:T:A:6E4401068888888805072982FBA554FB43F67CF9654A68EE8E19408896BF160DF752E716238292E8AF1AC2098620CE712EE561D743602466915E42F1105D9C67CD9082A54504E4F099E65A7656B930C73A30F94E775122D2FDF074B5035CFAA7E0050BF302612FAAE03A77989B\n'
# C1 frame B, multical21 76348799 (from simulations/simulation_c1.txt).
printf 'RX:4000:-62:C:B:2C442D2C998734761B168D2091D37CAC21576C7802FF207100041308190000441308190000615B7F616713FD65\n'
exec cat >/dev/null
