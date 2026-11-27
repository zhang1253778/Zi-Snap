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
DIRECTIVES = re.compile(r'^[ \t]*#[ \t]*(\w+)\b([^\n]*)', re.MULTILINE)
HEADER_NAME = re.compile(r'<([^>\n]+)>|"([^"\n]+)"')
MACRO_DEFINITION = re.compile(r'([A-Za-z_]\w*)(.*)')
IDENTIFIER = re.compile(r'[A-Za-z_]\w*')
UI_TYPES = ("QSaveFile", "QImageReader", "QImageWriter", "QSettings", "QNetworkAccessManager", "QClipboard")
UI_HEADERS = {name.lower() for name in UI_TYPES}
UI_APIS = re.compile(
    r"\b(?:" + "|".join(UI_TYPES) + r")\b|\b(?:Q(?:Gui)?Application\s*::|qApp\s*->)\s*clipboard\s*\("
)
CORE_MODULES = {"qtcore", "qtgui", "qtnetwork", "qtconcurrent"}
QT_MODULE = re.compile(r"qt[a-z][a-z0-9]*")
STYLESHEET_CALL = re.compile(r'\b(setStyleSheet|setProperty)\s*\(')
PROPERTY_NAME = re.compile(r'\s*((?:"[A-Za-z]*"\s*)+),')
DYNAMIC_STYLE_MARKER = re.compile(r"//[ \t]*arch-guard: allow-dynamic-style[ \t]*")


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


def include_target(operand, macros, *, angle_tokens_known):
    aliases = set()
    while operand in macros and operand not in aliases:
        aliases.add(operand)
        operand = macros[operand]
    match = HEADER_NAME.fullmatch(operand)
    if not match:
        return None
    angle_header, quoted_header = match.groups()
    if aliases and angle_header and (
        not angle_tokens_known or any(word in macros for word in IDENTIFIER.findall(angle_header))
    ):
        return None
    return angle_header or quoted_header


def violations(source, module, headers, *, theme_manager=False):
    splices = []
    removed = 0

    def splice(match):
        nonlocal removed
        splices.append(match.start() - removed)
        removed += len(match[0])
        return ""

    source = LINE_SPLICE.sub(splice, source)
    dynamic_style_lines = set()

    def strip_comment(match):
        if DYNAMIC_STYLE_MARKER.fullmatch(match[0]):
            dynamic_style_lines.add(source.count("\n", 0, match.start()))
        return blank(match[0]) if match[0].startswith("/") else match[0]

    source = COMMENTS_AND_LITERALS.sub(strip_comment, source)
    code = COMMENTS_AND_LITERALS.sub(lambda match: blank(match[0]), source)

    def physical_line(offset):
        return source.count("\n", 0, offset) + bisect_right(splices, offset) + 1

    macros = {}
    angle_tokens_known = True
    module_paths = {module.casefold(), module.casefold() + ".framework"}
    for match in DIRECTIVES.finditer(code):
        directive = match[1]
        argument = source[match.start(2):match.end(2)]
        operand = argument.strip()
        if directive == "define":
            name, body = MACRO_DEFINITION.fullmatch(operand).groups()
            if body.startswith("("):
                macros.pop(name, None)
            else:
                macros[name] = body.strip()
            continue
        if directive == "undef":
            macros.pop(operand, None)
            continue
        if directive != "include":
            angle_tokens_known = angle_tokens_known and not macros
            macros.clear()
            continue

        target = include_target(operand, macros, angle_tokens_known=angle_tokens_known)
        # Headers may change macros, including tokens inside an angle-bracket macro.
        macros.clear()
        angle_tokens_known = False
        line = physical_line(match.start(2) + len(argument) - len(argument.lstrip()))
        if target is None:
            yield line, f"#include {operand} has no verifiable header path"
            continue
        header = PurePosixPath(target.replace("\\", "/"))
        basename = header.name.casefold()
        module_prefixes = {part.casefold().removesuffix(".framework") for part in header.parts[:-1]}
        non_core_module = module == "QtWidgets" and any(
            QT_MODULE.fullmatch(prefix) and prefix not in CORE_MODULES for prefix in module_prefixes
        )
        if (module_paths.intersection(part.casefold() for part in header.parts)
                or basename in headers
                or non_core_module
                or (module == "QtWidgets" and (basename.startswith("qtopenglwidgets")
                                               or basename in {"qopenglwidget", "qopenglwidget.h"}))
                or (module == "QtNetwork" and header.stem.lower() in UI_HEADERS)):
            yield line, target
    if module == "QtNetwork":
        code = DIRECTIVES.sub(lambda match: blank(match[0]) if match[1] == "include" else match[0], code)
        for match in UI_APIS.finditer(code):
            yield physical_line(match.start()), " ".join(match[0].split())
        if not theme_manager:
            for match in STYLESHEET_CALL.finditer(code):
                if match[1] == "setProperty":
                    name = PROPERTY_NAME.match(source, match.end())
                    if not name or "".join(name[1].split('"')[1::2]) != "styleSheet":
                        continue
                line = code.count("\n", 0, match.start())
                marker = line if line in dynamic_style_lines else line - 1
                if marker in dynamic_style_lines:
                    dynamic_style_lines.remove(marker)
                else:
                    usage = 'setProperty("styleSheet", ...)' if match[1] == "setProperty" else "setStyleSheet("
                    yield physical_line(match.start()), usage


def check_samples(rules):
    fixtures = [
        ("ui", "QGuiApplication /*c*/ ::clipboard();", 1),
        ("ui", "qApp->clipboard();", 1),
        ("core", "#include <QtWidgets/QWidget>", 1),
        ("ui", "#include <QtNetwork/QNetworkAccessManager>", 1),
        ("core", '#include "QComboBox"', 1),
        ("core", "#include <qtwidgets/qwidget.h>", 1),
        ("core", "#include <QtOpenGLWidgets/QOpenGLWidget>", 1),
        ("core", "#include <QtQuickWidgets/QQuickWidget>", 1),
        ("core", "#define UI_HEADER <QtQuickWidgets/QQuickWidget>\n#include UI_HEADER", 2),
        ("core", '#include "headers.h"\n#include UI_HEADER\n#undef UI_HEADER\n#define UI_HEADER <QtCore/QObject>', 2),
        ("core", "#define QtCore QtQuickWidgets\n#if 1\n#define HEADER <QtCore/QQuickWidget>\n#include HEADER\n#endif", 4),
        ("ui", '#define NET_HEADER "QtNetwork/QNetworkReply"\n#define HEADER NET_HEADER\n#include HEADER', 3),
        ("core", "#define HEADER(Module) <Module/QQuickWidget>\n#include HEADER(QtQuickWidgets)", 2),
        ("core", "#include <QtSvgWidgets/QSvgWidget>", 1),
        ("core", "#include <QtExample/QExample>", 1),
        ("core", "#include <QOpenGLWidget>", 1),
        ("core", "#include \\\n  <QtWidgets/QWidget>", 2),
        ("ui", "#include \\\n  <QtNetwork/QNetworkReply>", 2),
        ("ui", "qApp-\\\n>clip\\\nboard();", 1),
        ("ui", '#include "QNetworkReply"', 1),
        ("ui", "/* comment\n   with newline */\nQClipboard* clipboard;", 3),
        ("ui", '#include "QClipboard"', 1),
        ("ui", "QApplication\n :: clipboard();", 1),
        ("ui", '#include "QSaveFile"', 1),
        ("ui", "widget->setStyleSheet (\"color: red\");", 1),
        ("ui", "widget->setStyleSheet\n (theme);", 1),
        ("ui", 'widget.setProperty("styleSheet", QStringLiteral("color: red"));', 1),
        ("ui", 'widget.setProperty(\n /* name */ "styleSheet", theme);', 1),
        ("ui", 'widget.setProperty("style" /* name */ "Sheet", theme);', 1),
        ("ui", "/* // arch-guard: allow-dynamic-style */\nwidget->setStyleSheet(theme);", 2),
        ("ui", "// arch-guard: allow-dynamic-style\nwidget->setStyleSheet(a); other->setStyleSheet(b);", 2),
    ]
    for layer, source, expected_line in fixtures:
        findings = list(violations(source, *rules[layer]))
        if not any(line == expected_line for line, _ in findings):
            sys.exit(f"Architecture guard missed {layer} fixture on line {expected_line}: {source}")
    if list(violations("// QClipboard\n/* qApp->clipboard() */", *rules["ui"])):
        sys.exit("Architecture guard reported a comment as code")
    if list(violations("// continued comment \\\nqApp->clipboard();", *rules["ui"])):
        sys.exit("Architecture guard reported a continued comment as code")
    for module in ("QtCore", "QtGui", "QtNetwork", "QtConcurrent"):
        if list(violations(f"#include <{module}/all>", *rules["core"])):
            sys.exit(f"Architecture guard rejected allowlisted module {module}")
    if list(violations("#define CORE_HEADER <QtCore/QObject>\n#include CORE_HEADER", *rules["core"])):
        sys.exit("Architecture guard rejected an allowlisted header macro")
    if list(violations('#include "headers.h"\n#define CORE_HEADER "QtCore/QObject"\n#include CORE_HEADER', *rules["core"])):
        sys.exit("Architecture guard rejected a quoted allowlisted header macro")
    if list(violations('widget.setProperty("objectName", "styleSheet");', *rules["ui"])):
        sys.exit("Architecture guard rejected an unrelated property")
    if list(violations('widget.setProperty("styleSheet" "Accent", theme);', *rules["ui"])):
        sys.exit("Architecture guard rejected a different concatenated property")
    if list(violations("// arch-guard: allow-dynamic-style\nwidget->setStyleSheet(theme);", *rules["ui"])):
        sys.exit("Architecture guard rejected an explicitly marked dynamic style")
    if list(violations("app.setStyleSheet(theme);", *rules["ui"], theme_manager=True)):
        sys.exit("Architecture guard rejected the global theme manager")


parser = argparse.ArgumentParser()
parser.add_argument("source_root", type=Path)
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
    for path in sorted((args.source_root / layer).rglob("*")):
        if path.suffix in SOURCE_SUFFIXES:
            source = path.read_text(encoding="utf-8")
            relative = path.relative_to(args.source_root.parent)
            theme_manager = path.parent == args.source_root / "ui/theme" and path.stem == "theme_manager"
            for line, usage in violations(source, *rule, theme_manager=theme_manager):
                findings.append(f"{relative}:{line}: {usage}")
if findings:
    sys.exit("Architecture boundary violations:\n" + "\n".join(findings))
