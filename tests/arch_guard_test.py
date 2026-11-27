import argparse
import re
import sys
from bisect import bisect_right
from pathlib import Path, PurePosixPath


SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".m", ".mm"}
LINE_SPLICE = re.compile(r"\\[ \t]*\r?\n")
COMMENTS_AND_LITERALS = re.compile(
    r'//[^\n]*|/\*.*?\*/|R"(?P<delimiter>[^()\s\\]{0,16})\(.*?\)(?P=delimiter)"'
    r'|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)
INCLUDES = re.compile(r'^\s*#\s*include\s*[<"]([^>"\n]+)[>"]', re.MULTILINE)
UI_TYPES = ("QSaveFile", "QImageReader", "QImageWriter", "QSettings", "QNetworkAccessManager", "QClipboard")
UI_HEADERS = {name.lower() for name in UI_TYPES}
UI_APIS = re.compile(
    r"\b(?:" + "|".join(UI_TYPES) + r")\b|\b(?:Q(?:Gui)?Application\s*::|qApp\s*->)\s*clipboard\s*\("
)


def blank(text):
    return re.sub(r"[^\n]", " ", text)


def sdk_headers(module, include_dirs):
    headers = set()
    for root in include_dirs:
        for directory in (root, root / module, root / "Headers", root / (module + ".framework") / "Headers"):
            if (directory / module).is_file():
                headers.update(path.name.casefold() for path in directory.iterdir() if path.is_file())
    if not headers:
        sys.exit(f"Cannot locate the {module} headers in the configured Qt SDK")
    return headers


def violations(source, module, headers):
    splices = []
    removed = 0

    def splice(match):
        nonlocal removed
        splices.append(match.start() - removed)
        removed += len(match[0])
        return ""

    source = LINE_SPLICE.sub(splice, source)
    source = COMMENTS_AND_LITERALS.sub(
        lambda match: blank(match[0]) if match[0].startswith("/") else match[0], source
    )

    def physical_line(offset):
        return source.count("\n", 0, offset) + bisect_right(splices, offset) + 1

    module_paths = {module.casefold(), module.casefold() + ".framework"}
    if module == "QtWidgets":
        module_paths.update(("qtopenglwidgets", "qtopenglwidgets.framework"))
    for match in INCLUDES.finditer(source):
        header = PurePosixPath(match[1].replace("\\", "/"))
        basename = header.name.casefold()
        if (module_paths.intersection(part.casefold() for part in header.parts)
                or basename in headers
                or (module == "QtWidgets" and (basename.startswith("qtopenglwidgets")
                                               or basename in {"qopenglwidget", "qopenglwidget.h"}))
                or (module == "QtNetwork" and header.stem.lower() in UI_HEADERS)):
            yield physical_line(match.start(1)), match[1]
    if module == "QtNetwork":
        code = INCLUDES.sub(lambda match: blank(match[0]), source)
        code = COMMENTS_AND_LITERALS.sub(lambda match: blank(match[0]), code)
        for match in UI_APIS.finditer(code):
            yield physical_line(match.start()), " ".join(match[0].split())


def check_samples(rules):
    fixtures = [
        ("ui", "QGuiApplication /*c*/ ::clipboard();", 1),
        ("ui", "qApp->clipboard();", 1),
        ("core", "#include <QtWidgets/QWidget>", 1),
        ("ui", "#include <QtNetwork/QNetworkAccessManager>", 1),
        ("core", '#include "QComboBox"', 1),
        ("core", "#include <qtwidgets/qwidget.h>", 1),
        ("core", "#include <QtOpenGLWidgets/QOpenGLWidget>", 1),
        ("core", "#include <QOpenGLWidget>", 1),
        ("core", "#include \\\n  <QtWidgets/QWidget>", 2),
        ("ui", "#include \\\n  <QtNetwork/QNetworkReply>", 2),
        ("ui", "qApp-\\\n>clip\\\nboard();", 1),
        ("ui", '#include "QNetworkReply"', 1),
        ("ui", "/* comment\n   with newline */\nQClipboard* clipboard;", 3),
        ("ui", '#include "QClipboard"', 1),
        ("ui", "QApplication\n :: clipboard();", 1),
        ("ui", '#include "QSaveFile"', 1),
    ]
    for layer, source, expected_line in fixtures:
        findings = list(violations(source, *rules[layer]))
        if not any(line == expected_line for line, _ in findings):
            sys.exit(f"Architecture guard missed {layer} fixture on line {expected_line}: {source}")
    if list(violations("// QClipboard\n/* qApp->clipboard() */", *rules["ui"])):
        sys.exit("Architecture guard reported a comment as code")
    if list(violations("// continued comment \\\nqApp->clipboard();", *rules["ui"])):
        sys.exit("Architecture guard reported a continued comment as code")


parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
parser.add_argument("--widgets", nargs="+", type=Path, required=True)
parser.add_argument("--network", nargs="+", type=Path, required=True)
args = parser.parse_args()
rules = {
    "core": ("QtWidgets", sdk_headers("QtWidgets", args.widgets)),
    "ui": ("QtNetwork", sdk_headers("QtNetwork", args.network)),
}
check_samples(rules)

findings = []
for layer, rule in rules.items():
    for path in sorted((args.root / layer).rglob("*")):
        if path.suffix in SOURCE_SUFFIXES:
            source = path.read_text(encoding="utf-8")
            for line, usage in violations(source, *rule):
                findings.append(f"{path.relative_to(args.root)}:{line}: {usage}")
if findings:
    sys.exit("Architecture boundary violations:\n" + "\n".join(findings))
