"""Write native/stations-gb.h, the railway stations of Great Britain, for the phone's own search.

    python3 scripts/stations.py TABLE.csv

The table is number 1410 of the Office of Rail and Road, "Passenger entries and exits and interchanges
by station", from https://dataportal.orr.gov.uk/statistics/usage/estimates-of-station-usage/. It comes
out once a year, under the Open Government Licence v3.0. The busiest stations are first, because that is
how the phone offers them. Each has the three letters that timetables use, and the ticket site's
addresses as well.
"""
import csv
from pathlib import Path
import re
import sys

TARGET = Path(__file__).resolve().parent.parent / "native/stations-gb.h"
# The number of all the stations of London, as a ticket to London counts for each of them.
GROUPS = [("1072", "London (any station)")]
# What the ticket site, ticket.southernrailway.com, calls by another name, and what it doesn't sell to. Its own list
# is at https://api.southernrailway.com/config/stations, and this is how the two differed in January 2027.
OTHER = {"GLT": "THN"}
MISSING = {"MNS", "PRI"}        # Maghull North, Portway Park and Ride


def rows(path):
    with open(path, encoding="utf-8-sig", newline="") as file:
        head, *body = csv.reader(file)
    at = {}
    for want in ("Station name", "Rank", "(TLC)"):
        found = [i for i, name in enumerate(head) if name.strip().endswith(want)]
        if len(found) != 1:
            raise ValueError(f"The table has no single column {want}")
        at[want] = found[0]
    for row in body:
        if len(row) != len(head):
            continue
        # "[note 1]" and the remark at Heathrow are about the table, not the station.
        name = re.sub(r" (\[note \d+\]|\(Rail Station Only\))$", "", row[at["Station name"]].strip())
        rank, letters = (row[at[key]].strip() for key in ("Rank", "(TLC)"))
        if not re.fullmatch("[A-Z]{3}", letters) or not re.fullmatch(r"[A-Za-z0-9 .,'()&/-]{2,48}", name):
            raise ValueError(f"Odd station: {row}")
        rank = rank.replace(",", "")
        if letters not in MISSING:
            yield int(rank) if rank.isdigit() else 9999, name, OTHER.get(letters, letters)


def main(path):
    found = sorted(rows(path))
    if not 2500 < len(found) < 3000 or len({code for _, _, code in found}) != len(found):
        raise ValueError("That isn't the whole table")
    lines = [*GROUPS, *((code, name) for _, name, code in found)]
    TARGET.write_text(
        "// Made by scripts/stations.py. Don't edit. Contains data of the Office of Rail and Road,\n"
        "// table 1410, licensed under the Open Government Licence v3.0.\n"
        "// A code of four characters, then the name. The busiest are first.\n"
        f"enum {{ STATIONS = {len(lines)} }};\nstatic const char stations[] =\n"
        + "".join(f'"{code:<4}{name}\\0"\n' for code, name in lines) + ";\n", encoding="ascii")
    print(len(lines), "stations")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
