#!/usr/bin/env python3
# PWM of croc measured with the Analog Discovery 2 logic analyzer (WaveForms SDK), for step 12 (s12_pwm).
# AD2 DIO 2 on JA8 (pad 0, PWM ch0), DIO 3 on JA10 (pad 2, PWM ch2), GND on a Pmod pin 5 or 11.
#   python3 ad2_pwm.py [rate_hz] [dio_a dio_b]      (default 200000 2 3)
# Prints, for each pin: frequency, duty, and the number of periods seen. Then, for the half bridge of phase B
# (ch0 high side, on while low; ch2 low side, on while high): samples with both gates on, and the dead times.
# Expected at 1 kHz (phase A): ch0 duty 24.7 %, ch2 duty 74.2 %. Phase B: ch0 high 63.9 % (on 35 of 97 steps),
# ch2 duty 48.5 %, no overlap, dead times 5 and 10 steps (5.2 and 10.3 % of the period).
# Close the WaveForms app first: only one program can open the AD2.
import sys
import time
from ctypes import cdll, c_int, c_uint, c_double, c_ubyte, byref, create_string_buffer

rate = float(sys.argv[1]) if len(sys.argv) > 1 else 200e3
dio = [int(sys.argv[2]), int(sys.argv[3])] if len(sys.argv) > 3 else [2, 3]

dwf = cdll.LoadLibrary("/Library/Frameworks/dwf.framework/dwf")
h = c_int()
if dwf.FDwfDeviceOpen(c_int(-1), byref(h)) == 0 or h.value == 0:
    err = create_string_buffer(512)
    dwf.FDwfGetLastErrorMsg(err)
    sys.exit("AD2 open failed: " + err.value.decode(errors="replace"))
try:
    hz = c_double()
    dwf.FDwfDigitalInInternalClockInfo(h, byref(hz))
    div = max(1, round(hz.value / rate))
    rate = hz.value / div
    nmax = c_int()
    dwf.FDwfDigitalInBufferSizeInfo(h, byref(nmax))
    n = nmax.value
    dwf.FDwfDigitalInDividerSet(h, c_uint(div))
    dwf.FDwfDigitalInSampleFormatSet(h, c_int(16))
    dwf.FDwfDigitalInBufferSizeSet(h, c_int(n))
    dwf.FDwfDigitalInTriggerSourceSet(h, c_ubyte(0))  # none: start at once
    dwf.FDwfDigitalInConfigure(h, c_int(0), c_int(1))
    st = c_ubyte()
    t0 = time.time()
    while True:
        dwf.FDwfDigitalInStatus(h, c_int(1), byref(st))
        if st.value == 2:  # DwfStateDone
            break
        if time.time() - t0 > 5:
            sys.exit("AD2 capture timeout")
        time.sleep(0.01)
    buf = (c_ubyte * (2 * n))()
    dwf.FDwfDigitalInStatusData(h, buf, c_int(2 * n))
finally:
    dwf.FDwfDeviceCloseAll()

words = [buf[2 * i] | (buf[2 * i + 1] << 8) for i in range(n)]
print(f"{n} samples at {rate / 1e3:.1f} kHz ({n / rate * 1e3:.1f} ms)")
bits = {}
for d in dio:
    b = [(w >> d) & 1 for w in words]
    bits[d] = b
    rises = [i for i in range(1, n) if b[i] and not b[i - 1]]
    if len(rises) < 2:
        print(f"DIO {d}: level {b[0]}, no full period")
        continue
    span = rises[-1] - rises[0]
    periods = len(rises) - 1
    high = sum(b[rises[0]:rises[-1]])
    print(f"DIO {d}: {rate * periods / span:9.2f} Hz, duty {100 * high / span:5.1f} %, {periods} periods")

a, c = dio
on_a = [1 - x for x in bits[a]]  # ch0 high side: on while low (POL 1)
on_c = bits[c]
both = sum(1 for x, y in zip(on_a, on_c) if x and y)
print(f"bridge (DIO {a} on while low, DIO {c} on while high): both on in {both} samples")
# dead times: from the end of one gate's on time to the start of the other's
gaps = {"a->c": [], "c->a": []}
last_off = None
for i in range(1, n):
    if on_a[i - 1] and not on_a[i]:
        last_off = ("a", i)
    if on_c[i - 1] and not on_c[i]:
        last_off = ("c", i)
    if last_off and not on_c[i - 1] and on_c[i] and last_off[0] == "a":
        gaps["a->c"].append(i - last_off[1])
    if last_off and not on_a[i - 1] and on_a[i] and last_off[0] == "c":
        gaps["c->a"].append(i - last_off[1])
for k, g in gaps.items():
    if g:
        print(f"dead time {k}: {min(g) / rate * 1e6:.1f} to {max(g) / rate * 1e6:.1f} us ({len(g)} edges)")
