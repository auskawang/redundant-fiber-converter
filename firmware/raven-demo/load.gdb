set tcp auto-retry on
set tcp connect-timeout 10
target extended-remote localhost:61234
# Write RAM directly over SWD, bypassing GDB's flash download operation.
restore build/blink.bin binary &__vector_table
compare-sections
set $pc = Reset_Handler
thbreak main
continue
