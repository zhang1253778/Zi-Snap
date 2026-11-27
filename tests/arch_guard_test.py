import re
import sys
from pathlib import Path


ui = Path(sys.argv[1])
banned = re.compile(r"\b(?:QSaveFile|QImageReader)\b")
violations = []
for path in sorted(ui.rglob("*")):
    if path.suffix not in {".c", ".cc", ".cpp", ".cxx", ".h", ".hpp", ".hxx", ".m", ".mm"}:
        continue
    for line_number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if banned.search(line):
            violations.append(f"ui/{path.relative_to(ui)}:{line_number}: {line.strip()}")

if violations:
    sys.exit("Use ImageIO or ExportService instead of file codecs in UI:\n" + "\n".join(violations))
