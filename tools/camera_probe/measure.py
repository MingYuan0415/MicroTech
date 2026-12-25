"""Compare a captured preview to point sampling and 2x2 RGB565 means."""
from argparse import ArgumentParser
from array import array
from math import sqrt
from pathlib import Path
import sys

from capture import unpack


def pixels(data):
    words = array("H", data)
    if sys.byteorder == "big":
        words.byteswap()
    return words


def sample(source, x, y):
    offset = y * 2560 + 320 + x * 2
    block = (source[offset], source[offset + 1],
             source[offset + 1280], source[offset + 1281])
    mean = floor = 0
    for shift, mask in ((0, 31), (5, 63), (11, 31)):
        total = sum((p >> shift) & mask for p in block)
        mean |= ((total + 2) // 4) << shift
        floor |= (total // 4) << shift
    return block[0], mean, floor


def high_frequency(values, width):
    """RMS horizontal second differences in an 8-bit scale per channel."""
    sums = [0, 0, 0]
    count = 0
    for i in range(1, len(values) - 1):
        if not 0 < i % width < width - 1:
            continue
        for channel, (shift, mask) in enumerate(((11, 31), (5, 63), (0, 31))):
            left, center, right = ((v >> shift) & mask for v in values[i-1:i+2])
            sums[channel] += ((left - 2 * center + right) * 255 / mask) ** 2
        count += 1
    return [round(sqrt(total / count), 2) for total in sums]


def measure(path, roi):
    sequence, (isp, preview, panel, _) = unpack(path.read_bytes())
    source, view = pixels(isp), pixels(preview)
    matches = [0, 0, 0]
    points, means, actuals = [], [], []
    x0, y0, w, h = roi
    if x0 < 0 or y0 < 0 or w < 3 or h < 1 or x0 + w > 320 or y0 + h > 480:
        raise ValueError("invalid preview ROI")
    for index, actual in enumerate(view):
        y, x = divmod(index, 320)
        point, mean, floor = sample(source, x, y)
        matches[0] += point == actual
        matches[1] += mean == actual
        matches[2] += floor == actual
        if x0 <= x < x0 + w and y0 <= y < y0 + h:
            points.append(point)
            means.append(mean)
            actuals.append(actual)
    print(path, "seq", sequence, "matching pixels out of", len(view),
          "point", matches[0], "rounded", matches[1], "floor", matches[2])
    print("ROI", roi, "RGB second-difference RMS (includes edges and texture)",
          "point", high_frequency(points, w), "rounded", high_frequency(means, w),
          "device", high_frequency(actuals, w))
    if max(matches) != len(view):
        raise ValueError("preview does not exactly match any reference")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path, nargs="+")
    parser.add_argument("--roi", nargs=4, type=int, default=(0, 0, 320, 480),
                        metavar=("X", "Y", "WIDTH", "HEIGHT"))
    args = parser.parse_args()
    for path in args.path:
        measure(path, args.roi)
