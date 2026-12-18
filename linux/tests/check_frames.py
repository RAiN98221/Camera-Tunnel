#!/usr/bin/env python3
"""Looks for torn and stuck pictures in frames recorded from the probe's camera
(raw 1920x1080 NV12): the white bar must be at the same place from top to bottom
in each, and must have moved on from one to the next."""
import sys

WIDTH, HEIGHT = 1920, 1080
SIZE = WIDTH * HEIGHT * 3 // 2


def bar(frame, row):
    return frame[row * WIDTH:(row + 1) * WIDTH].find(b"\xeb")


frames = torn = stuck = backwards = 0
last = None
with open(sys.argv[1], "rb") as file:
    while len(frame := file.read(SIZE)) == SIZE:
        places = {bar(frame, row) for row in range(0, HEIGHT, 40)}
        frames += 1
        if frames <= 2:
            continue  # the dark picture from before, and the change from it
        torn += len(places) != 1
        place = places.pop()
        if last is not None:
            step = (place - last) % WIDTH
            stuck += step == 0
            backwards += step > WIDTH // 2
        last = place
print(f"{frames} frames: {torn} torn, {stuck} shown twice, {backwards} out of order")
sys.exit(0 if frames >= 80 and torn == 0 and stuck <= 3 and backwards == 0 else 1)
