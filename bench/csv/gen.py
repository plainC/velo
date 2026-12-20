# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write one of the csv benchmark's files (bench/csv/README.md), seeded, so
two runs of one shape and size write the same bytes.

    python3 -I gen.py <narrow|quoted|wide> <bytes> <out-path> [seed]

narrow: `id,name,qty,price,flag`, no quotes. quoted: the same columns, a
third of the names quoted and holding `""`, `,` and a line break. wide: 100
int columns `c0..c99`. Every file has a header row, CRLF line ends and ASCII
text only, so a byte count and a character count agree. Rows are written
until the file holds at least <bytes> bytes.
"""

import os
import random
import sys

WORDS = ["alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf",
         "hotel", "india", "juliet", "kilo", "lima", "mike", "november"]


def narrow_row(rng, i, quoted):
    name = f"{rng.choice(WORDS)} {rng.choice(WORDS)}"
    if quoted and i % 3 == 0:
        name = f'"{name}, ""{rng.choice(WORDS)}""\r\n{rng.choice(WORDS)}"'
    qty = rng.randrange(1000)
    price = f"{rng.randrange(100000) / 100:.2f}"
    flag = "yes" if rng.random() < 0.5 else "no"
    return f"{i},{name},{qty},{price},{flag}\r\n"


def wide_row(rng):
    return ",".join(str(rng.randrange(100000)) for _ in range(100)) + "\r\n"


def main(argv):
    if len(argv) not in (4, 5) or argv[1] not in ("narrow", "quoted", "wide"):
        sys.stderr.write(__doc__)
        return 2
    shape = argv[1]
    want = int(argv[2])
    seed = int(argv[4]) if len(argv) == 5 else 1348
    rng = random.Random(seed)
    if shape == "wide":
        header = ",".join(f"c{k}" for k in range(100)) + "\r\n"
    else:
        header = "id,name,qty,price,flag\r\n"
    # Written row by row into <out>.tmp, renamed into place when whole, so
    # memory stays flat and a killed run leaves no short file behind.
    tmp = argv[3] + ".tmp"
    with open(tmp, "w", encoding="ascii", newline="") as f:
        f.write(header)
        size = len(header)
        i = 0
        while size < want:
            if shape == "wide":
                row = wide_row(rng)
            else:
                row = narrow_row(rng, i, shape == "quoted")
            f.write(row)
            size += len(row)
            i += 1
    os.replace(tmp, argv[3])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
