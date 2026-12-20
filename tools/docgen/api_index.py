# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""docs/api/README.md: the index of the generated API reference.

usage: api_index.py --stdlib-index <json> --out <file>
"""

import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from api_common import header, md_text  # noqa: E402


def main(argv):
    args = dict(zip(argv[1::2], argv[2::2]))
    with open(args["--stdlib-index"], encoding="utf-8") as f:
        modules = json.load(f)
    out = [header(), "# Velo API reference\n\n",
           "Generated from the sources: the standard library's docstrings "
           "and comments, and the C runtime's doxygen comments. For one "
           "declaration, `velo --outline <module>` and `velo --slice "
           "<module>.<name>` answer from the compiler.\n\n",
           "## Standard library\n\n",
           "`import <module>`; one page per module.\n\n",
           "| Module | Description |\n|---|---|\n"]
    for module, brief in modules:
        out.append("| [`%s`](stdlib/%s.md) | %s |\n"
                   % (module, module, md_text(brief).replace("|", "\\|")))
    out.append("\n## C runtime\n\nThe headers under `include/velo/`, one "
               "page each: [the C runtime index](c/c-runtime.md).\n")
    with open(args["--out"], "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(out))


if __name__ == "__main__":
    main(sys.argv)
