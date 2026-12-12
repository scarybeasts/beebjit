#!/bin/sh
set -e

echo 'Checking debugger PC change.'
# This stops at the RESET entry, a 2 byte LDA #, points PC at a NOP at $2000
# and steps once. The NOP must run, leaving PC at $2001.
./beebjit -headless -debug -mode interp \
    -commands "writem 2000 ea;eval pc=0x2000;s;eval '(pc==0x2001)||bail';q" \
    > /dev/null

# This checks that all 64k of memory saves in one go and loads back.
echo 'Checking savemem / loadmem of 64k.'
TMP_MEM=$(mktemp)
./beebjit -headless -debug \
    -commands "writem 2000 5a;writem 7fff a5;savemem $TMP_MEM 0 10000;q" \
    > /dev/null
SAVEMEM_SIZE=$(wc -c < "$TMP_MEM")
if [ "$SAVEMEM_SIZE" -ne 65536 ]; then
  rm -f "$TMP_MEM"
  echo "FAIL: savemem file size $SAVEMEM_SIZE, expected 65536"
  exit 1
fi
./beebjit -headless -debug -commands \
"loadmem $TMP_MEM 0;\
eval '(mem[0x2000]==0x5a)||bail';\
eval '(mem[0x7fff]==0xa5)||bail';\
q" \
    > /dev/null
rm -f "$TMP_MEM"

# This checks that a key pressed in the debugger reaches the keyboard before
# the next instruction. At the BASIC prompt the keyboard is in auto-scan, so
# the key shows at once as a CA2 interrupt flag in the system VIA.
echo 'Checking debugger keydown.'
./beebjit -headless -fast -accurate -debug \
    -commands "breakat 2000000;c;keydown 90;eval '(sysvia_r[13]&1)||bail';q" \
    > /dev/null

echo 'Checking debugger initiated IRQs fire correctly.'
TMP_CAP=$(mktemp)
TMP_CAP2=$(mktemp)
./beebjit -mode interp -headless -fast -accurate -debug -capture $TMP_CAP \
    -commands "b ffe0;c;keyup 65;keydown 65;s;s;eval '(pc==0xDC1C)||bail';q" \
    > /dev/null

echo 'Checking replay and capture.'
./beebjit -mode interp -headless -fast -accurate -debug -replay $TMP_CAP \
    -commands "b ffe0;c;s;s;eval '(pc==0xDC1C)||bail';q" \
    > /dev/null
./beebjit -mode interp -headless -fast -accurate \
    -replay $TMP_CAP -capture $TMP_CAP2 \
    -cycles 755000 \
    > /dev/null
./beebjit -mode interp -headless -fast -accurate -debug -replay $TMP_CAP2 \
    -commands "b ffe0;c;s;s;eval '(pc==0xDC1C)||bail';q" \
    > /dev/null
rm -f "$TMP_CAP"
rm -f "$TMP_CAP2"

echo 'Checking early replay event bug.'
TMP_CAP=$(mktemp)
./beebjit -mode interp -headless -fast -accurate -capture $TMP_CAP \
    -commands "keydown 65;c" \
    -cycles 1000 \
    > /dev/null
./beebjit -mode interp -headless -fast -accurate -replay $TMP_CAP \
    -cycles 1000 \
    > /dev/null
rm -f "$TMP_CAP"

echo 'Checking JIT crash after hard reset.'
./beebjit -headless -mode jit -fast -accurate -debug \
    -commands 'b 8003;c;hard;c;q' \
    > /dev/null

echo 'Checking breakpoint commands.'
# $2000: LDX #5; DEX; BNE $2002; JMP $2005. The breakpoint on the DEX hits 5
# times. A stopping breakpoint's commands run before the rest of the script, and
# not for stops skipped by "c <n>". A nostop breakpoint's commands run at every
# hit without stopping.
./beebjit -headless -debug -mode interp -commands \
"writem 2000 a2 05 ca d0 fd 4c 05 20;\
eval pc=0x2000;\
b 2002 commands 'writem 71 aa';\
c;\
eval '(mem[0x71]==0xaa)||bail';\
q" \
    > /dev/null
./beebjit -headless -debug -mode interp -commands \
"writem 2000 a2 05 ca d0 fd 4c 05 20;\
eval pc=0x2000;\
b 2002 commands 'eval mem[0x71]=mem[0x71]+1';\
c 3;\
eval '(mem[0x71]==1)||bail';\
eval '(x==3)||bail';\
q" \
    > /dev/null
./beebjit -headless -debug -mode interp -commands \
"writem 2000 a2 05 ca d0 fd 4c 05 20;\
eval pc=0x2000;\
b 2002 nostop commands 'eval mem[0x71]=mem[0x71]+1';\
b 2005;\
c;\
eval '(mem[0x71]==5)||bail';\
q" \
    > /dev/null

# This checks WAV capture: 1.5s at 48kHz 16-bit mono is a 144044 byte file,
# and the samples are the same in fast mode as when switching to slow mode
# and back mid-run.
echo 'Checking WAV capture.'
TMP_WAV_FAST=$(mktemp)
TMP_WAV_SWITCH=$(mktemp)
./beebjit -headless -fast -accurate -cycles 3000000 \
    -wavfile $TMP_WAV_FAST \
    > /dev/null
./beebjit -headless -fast -accurate -debug -cycles 3000000 \
    -wavfile $TMP_WAV_SWITCH \
    -commands "breakat 1000000;c;fast;breakat 1500000;c;fast;c" \
    > /dev/null
WAV_SIZE=$(wc -c < "$TMP_WAV_FAST")
if [ "$WAV_SIZE" -ne 144044 ]; then
  rm -f "$TMP_WAV_FAST" "$TMP_WAV_SWITCH"
  echo "FAIL: WAV file size $WAV_SIZE, expected 144044"
  exit 1
fi
if ! cmp -s "$TMP_WAV_FAST" "$TMP_WAV_SWITCH"; then
  rm -f "$TMP_WAV_FAST" "$TMP_WAV_SWITCH"
  echo "FAIL: WAV capture differs after fast mode switches"
  exit 1
fi
rm -f "$TMP_WAV_FAST" "$TMP_WAV_SWITCH"

# This checks the SN76489 write log: booting takes 19 bytes, 5 bytes of log
# each, the same in fast mode as when switching to slow mode and back mid-run.
echo 'Checking SN76489 write log.'
TMP_SNLOG_FAST=$(mktemp)
TMP_SNLOG_SWITCH=$(mktemp)
./beebjit -headless -fast -accurate -cycles 6000000 \
    -opt sound:snlog=$TMP_SNLOG_FAST \
    > /dev/null
./beebjit -headless -fast -accurate -debug -cycles 6000000 \
    -opt sound:snlog=$TMP_SNLOG_SWITCH \
    -commands "breakat 1000000;c;fast;breakat 1400000;c;fast;c" \
    > /dev/null
SNLOG_SIZE=$(wc -c < "$TMP_SNLOG_FAST")
if [ "$SNLOG_SIZE" -ne 95 ]; then
  rm -f "$TMP_SNLOG_FAST" "$TMP_SNLOG_SWITCH"
  echo "FAIL: SN76489 write log size $SNLOG_SIZE, expected 95"
  exit 1
fi
if ! cmp -s "$TMP_SNLOG_FAST" "$TMP_SNLOG_SWITCH"; then
  rm -f "$TMP_SNLOG_FAST" "$TMP_SNLOG_SWITCH"
  echo "FAIL: SN76489 write log differs after fast mode switches"
  exit 1
fi
rm -f "$TMP_SNLOG_FAST" "$TMP_SNLOG_SWITCH"

echo 'Scripting tests OK.'
