"""Dump the GML of every decompiled object to plain .gml text files.

Usage: python tools/extract/dump_gml.py .freebuff/extracted .freebuff/gml
The output is a working copy for reading only. Do not commit it.
"""

import json
import os
import sys

EVENT_NAMES = {
    "0": "create",
    "1": "destroy",
    "2": "alarm",
    "3": "step",
    "4": "collision",
    "5": "keyboard",
    "6": "mouse",
    "7": "other",
    "8": "draw",
    "9": "keypress",
    "10": "keyrelease",
    "11": "trigger",
}


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else ".freebuff/extracted"
    dst = sys.argv[2] if len(sys.argv) > 2 else ".freebuff/gml"
    os.makedirs(dst, exist_ok=True)
    count = 0
    for name in sorted(os.listdir(os.path.join(src, "objects"))):
        if not name.endswith(".json"):
            continue
        data = json.load(open(os.path.join(src, "objects", name), encoding="utf-8"))
        objdir = os.path.join(dst, data["name"])
        os.makedirs(objdir, exist_ok=True)
        for event, subs in data.get("events", {}).items():
            for sub, actions in subs.items():
                text = "\n".join(
                    a["params"][0] for a in actions if a.get("params")
                ).replace("\r\n", "\n")
                if not text.strip():
                    continue
                label = "%s_%s_%s" % (
                    EVENT_NAMES.get(event, "ev" + event),
                    event,
                    sub,
                )
                path = os.path.join(objdir, label + ".gml")
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text + "\n")
                count += 1
    print("wrote %d event files to %s" % (count, dst))


if __name__ == "__main__":
    main()
