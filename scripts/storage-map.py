"""Generate the RAM probe's comparison table from the public TA-1168 map."""
from pathlib import Path
import re
import runpy

reference = runpy.run_path(str(Path(__file__).with_name("verify-phone-backup.py")))
layout = reference["stock_layout"]()
if len(layout) != 33:
    raise ValueError("Incomplete TA-1168 map")

print(f'static const unsigned long long capacity = {reference["SECTORS"]}ULL;')
print("static const struct partition expected[] = {")
end = 34
for number, (index, name, start, length) in enumerate(layout, 1):
    if (index != number or not re.fullmatch(r"[A-Za-z0-9_-]{1,36}", name)
            or start < end or length < 1 or start + length > reference["SECTORS"] - 33):
        raise ValueError(f"Invalid partition {number}")
    print(f'    {{"{name}", {start}, {length}}},')
    end = start + length
print("};")
