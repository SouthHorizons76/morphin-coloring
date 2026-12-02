"""Turn `dumpbin /exports obs.dll` output into a .def file for lib.exe."""
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
names = []
started = False
for line in open(src, encoding="utf-8", errors="replace"):
    if re.match(r"\s*ordinal\s+hint\s+RVA\s+name", line):
        started = True
        continue
    if not started:
        continue
    m = re.match(r"\s*\d+\s+[0-9A-F]+\s+(?:[0-9A-F]{8}\s+)?(\S+)", line)
    if m:
        names.append(m.group(1))
    elif line.strip() == "Summary":
        break

if not names:
    sys.exit("no exports parsed")
with open(dst, "w") as f:
    f.write("LIBRARY obs\nEXPORTS\n")
    f.writelines(f"    {n}\n" for n in names)
print(f"{len(names)} exports")
