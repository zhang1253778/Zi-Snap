import argparse
import re
import sys
from bisect import bisect_right
from collections import defaultdict
from pathlib import Path, PurePosixPath
from posixpath import normpath
from tempfile import TemporaryDirectory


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
UI_TYPES = (
    "QSaveFile", "QImageReader", "QImageWriter", "QSettings", "QNetworkAccessManager", "QClipboard",
    "LongImage", "VideoRecording", "GifRecording",
)
UI_HEADERS = {name.lower() for name in UI_TYPES}
UI_APIS = re.compile(
    r"\b(?:" + "|".join(UI_TYPES) + r")\b|\b(?:Q(?:Gui)?Application\s*::|qApp\s*->)\s*clipboard\s*\("
)
CORE_MODULES = {"qtcore", "qtgui", "qtnetwork", "qtconcurrent"}
QT_MODULE = re.compile(r"qt[a-z][a-z0-9]*")
STYLESHEET_CALL = re.compile(r'\b(setStyleSheet|setProperty)\s*\(')
PROPERTY_NAME = re.compile(r'\s*((?:"[A-Za-z]*"\s*)+),')
DYNAMIC_STYLE_MARKER = re.compile(r"//[ \t]*arch-guard: allow-dynamic-style[ \t]*")
CAPTURE_SESSION_APIS = re.compile(
    r"\b(?:CoordinateMapper|QTimer|QChronoTimer|QElapsedTimer|QBasicTimer)\b"
    r"|\b(?:startTimer|timerEvent)\s*\("
    r"|(?:\.|->)\s*(?:devicePixelRatio|setDevicePixelRatio)\s*\("
)
IMAGE_CALL = re.compile(
    r"(?:(?:\b\w+\s*)?(?:\.|->)\s*(?:\w+\s*::\s*)*|\b(?:QImage|QPainter)\s*::\s*)"
    r"(copy|drawImage|drawPixmap)\s*\("
)
SAVE_CALL = re.compile(r"(?:\.|->|::)\s*(?:QImage\s*::\s*)?(save)\s*\(")
CPP_NAME = r"(?:::\s*)?[a-zA-Z_]\w*(?:\s*::\s*[a-zA-Z_]\w*)*"
IMAGE_MEMBER_ADDRESS = re.compile(rf"&\s*({CPP_NAME})\s*::\s*(copy|drawImage|drawPixmap)\b")
USING_ALIAS = re.compile(r"\busing\s+(\w+)\s*=\s*([^;]+);")
TYPEDEF_ALIAS = re.compile(rf"\btypedef\s+({CPP_NAME})\s+(\w+)\s*;")
MEMBER_POINTER = re.compile(rf"void\s*\(\s*({CPP_NAME})\s*::\s*\*\s*\w*\s*\)\s*\(")
MEMBER_POINTER_CAST = re.compile(r"\bstatic_cast\s*<\s*([^<>]+)\s*>\s*\(\s*$")
MEMBER_POINTER_ASSIGN = re.compile(r"(\w+)\s+\w+\s*=\s*$")
CALL_DELIMITER = re.compile(r"[(){}\[\],]")
PIXMAP_DECLARATION = re.compile(r"\bQPixmap\s*(?:const\s+)?&{0,2}\s*([a-zA-Z_]\w*)\b")
PIXMAP_AUTO_DECLARATION = re.compile(r"\bauto\s+([a-zA-Z_]\w*)\s*=\s*([^;]+);")
PIXMAP_EXPRESSION = re.compile(r"(?:::\s*)?((?:\w+\s*(?:\.|->|::)\s*)*[a-zA-Z_]\w*)\s*([({])?")
PIXMAP_HEADER_SYMBOL = re.compile(
    r"\bnamespace\s+(?P<namespace>\w+(?:\s*::\s*\w+)*)\s*\{"
    rf"|\b(?P<return_type>QPixmap|QRectF?|auto)\s+(?P<function>{CPP_NAME})\s*\(|[{{}}]"
)
TRAILING_RETURN = re.compile(r"\s*->\s*(QPixmap|QRectF?)\b")
PARAMETER_TYPE = re.compile(rf"\s*(?:(?:const|volatile)\s+)*({CPP_NAME})")
TYPE_DECLARATION = re.compile(rf"({CPP_NAME})[\s*&]+([a-zA-Z_]\w*)\s*(?=[,;)=\{{])")
INTEGER_COORDINATE = re.compile(r"[+-]?\s*\d+")
RECORDING_FACTORY = re.compile(r"\b(?:createRecording|createVideoRecording)\b")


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


def arguments(code, start, closing):
    depth = 0
    for delimiter in CALL_DELIMITER.finditer(code, start):
        token = delimiter[0]
        if depth == 0 and token in (",", closing):
            yield start, delimiter.start()
            if token == closing:
                return
            start = delimiter.end()
        elif token in "([{":
            depth += 1
        elif token in ")]}":
            depth -= 1


def resolve_alias(name, aliases):
    seen = set()
    while name in aliases and name not in seen:
        seen.add(name)
        name = aliases[name].strip()
    return name


def parameter_type(argument, aliases):
    match = PARAMETER_TYPE.match(argument)
    if match is None:
        return None
    name = resolve_alias("".join(match[1].split()).lstrip(":"), aliases)
    return "".join(name.split()).lstrip(":")


def whole_painter_member(code, address, aliases):
    before = code[code.rfind(";", 0, address.start()) + 1:address.start()]
    cast = MEMBER_POINTER_CAST.search(before)
    assignment = MEMBER_POINTER_ASSIGN.search(before)
    if cast or assignment:
        signature = resolve_alias((cast or assignment)[1].strip(), aliases)
    else:
        signature = before.rsplit("=", 1)[0].rstrip()
    declaration = MEMBER_POINTER.search(signature)
    if not declaration or parameter_type(declaration[1], aliases) != "QPainter":
        return False
    types = tuple(parameter_type(signature[first:last], aliases)
                  for first, last in arguments(signature, declaration.end(), ")"))
    if address[2] == "drawPixmap" and types in (("int", "int", "QPixmap"), ("int", "int", "int", "int", "QPixmap")):
        return True
    image_type = "QPixmap" if address[2] == "drawPixmap" else "QImage"
    return len(types) == 2 and types[0] in {"QPoint", "QPointF", "QRect", "QRectF"} and types[1] == image_type


def header_pixmap_functions(code):
    namespaces = []
    for symbol in PIXMAP_HEADER_SYMBOL.finditer(code):
        if symbol["namespace"]:
            namespaces.append("".join(symbol["namespace"].split()))
        elif symbol["function"]:
            if not all(namespaces):
                continue
            args = list(arguments(code, symbol.end(), ")"))
            if not args:
                continue
            result = symbol["return_type"]
            if result == "auto":
                trailing = TRAILING_RETURN.match(code, args[-1][1] + 1)
                if not trailing:
                    continue
                result = trailing[1]
            parameters = tuple(parameter_type(code[start:end], {}) for start, end in args if code[start:end].strip())
            required = sum("=" not in code[start:end] for start, end in args if code[start:end].strip())
            name = "".join(symbol["function"].split())
            scope = "::".join(namespaces)
            yield "::".join([*namespaces, name]), (parameters, required, result, scope)
        elif symbol[0] == "{":
            namespaces.append("")
        elif namespaces:
            namespaces.pop()


def included_pixmap_functions(source_path, source_root):
    source_path = source_path.resolve()
    source_root = source_root.resolve()
    functions = set()
    visited = {source_path}
    pending = [source_path]
    while pending:
        path = pending.pop()
        source = LINE_SPLICE.sub("", path.read_text(encoding="utf-8"))
        source = COMMENTS_AND_LITERALS.sub(lambda match: blank(match[0]) if match[0].startswith("/") else match[0], source)
        code = COMMENTS_AND_LITERALS.sub(lambda match: blank(match[0]), source)
        if path != source_path:
            functions.update(header_pixmap_functions(code))
        for directive in DIRECTIVES.finditer(code):
            if directive[1] != "include":
                continue
            header = HEADER_NAME.fullmatch(source[directive.start(2):directive.end(2)].strip())
            if not header:
                continue
            target = header[1] or header[2]
            for directory in (path.parent, source_root / "ui", source_root / "core", source_root / "platform"):
                candidate = (directory / target).resolve()
                if candidate.is_relative_to(source_root) and candidate.is_file():
                    if candidate not in visited:
                        visited.add(candidate)
                        pending.append(candidate)
                    break
    return functions


def pixmap_overload(name, values, functions, declared_types, aliases):
    visible = [entry for entry in functions[name] if entry[1] <= len(values) <= len(entry[0])]
    results = {entry[2] for entry in visible}
    if len(results) <= 1:
        return results == {"QPixmap"}
    actual = []
    for value in values:
        if INTEGER_COORDINATE.fullmatch(value):
            actual.append("int")
        elif IDENTIFIER.fullmatch(value):
            actual.append(declared_types.get(value))
        else:
            constructor = re.match(rf"({CPP_NAME})\s*\{{.*\}}$", value, re.DOTALL)
            actual.append(parameter_type(constructor[1], aliases) if constructor else None)

    if None in actual:
        return False
    exact = {
        result for parameters, _, result, scope in visible
        if all(
            expected is not None and given in (expected, scope + "::" + expected)
            for given, expected in zip(actual, parameters)
        )
    }
    return exact == {"QPixmap"}


def pixmap_expression(pixmap, pixmap_names, pixmap_functions, declared_types, aliases):
    expression = PIXMAP_EXPRESSION.match(pixmap)
    if expression is None:
        return False
    name = "".join(expression[1].split())
    local_name = re.split(r"::|->|\.", name)[-1]
    if expression[2] is None:
        return local_name in pixmap_names and expression.end() == len(pixmap)
    closing = ")" if expression[2] == "(" else "}"
    pixmap_args = list(arguments(pixmap, expression.end(), closing))
    if not pixmap_args or pixmap_args[-1][1] + 1 != len(pixmap):
        return False
    if name in pixmap_functions:
        values = [pixmap[start:end].strip() for start, end in pixmap_args if pixmap[start:end].strip()]
        return pixmap_overload(name, values, pixmap_functions, declared_types, aliases)
    return "::" not in name and local_name in pixmap_names


def whole_pixmap_coordinates(code, args, pixmap_names, pixmap_functions, declared_types, aliases):
    x, y, pixmap = (code[start:end].strip() for start, end in args)
    if INTEGER_COORDINATE.fullmatch(x) and INTEGER_COORDINATE.fullmatch(y):
        return True
    return pixmap_expression(pixmap, pixmap_names, pixmap_functions, declared_types, aliases)


def violations(source, module, headers, *, theme_manager=False, ui_file=None, core_file=None, pixmap_functions=()):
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
        layer, source_file, forbidden = ("core", core_file, "ui") if module == "QtWidgets" else ("ui", ui_file, "internal")
        if ".." in header.parts and not header.is_absolute():
            for directory in (PurePosixPath(layer, source_file or "source.cpp").parent, PurePosixPath(layer)):
                resolved = PurePosixPath(normpath(directory / header))
                if resolved.parts and resolved.parts[0].casefold() == forbidden:
                    yield line, target
                    break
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
        for match in RECORDING_FACTORY.finditer(code):
            yield physical_line(match.start()), match[0]
        for match in SAVE_CALL.finditer(code):
            # Image encoding takes a destination. QPainter::save() only saves painter state.
            if not source[match.end():].lstrip().startswith(")"):
                yield physical_line(match.start(1)), "save(…, image output)"
        aliases = dict(USING_ALIAS.findall(code))
        aliases.update((name, target) for target, name in TYPEDEF_ALIAS.findall(code))
        for match in IMAGE_MEMBER_ADDRESS.finditer(code):
            owner = parameter_type(match[1], aliases).split("::")[-1]
            if (match[2] == "copy" and owner in {"QImage", "QPixmap"}) or (
                match[2] in {"drawPixmap", "drawImage"} and owner == "QPainter"
                and not whole_painter_member(code, match, aliases)
            ):
                yield physical_line(match.start()), match[0]
        pixmap_names = {"QPixmap", *PIXMAP_DECLARATION.findall(code)}
        functions = defaultdict(set)
        functions["QPixmap::fromImage"].add((("QImage", "Qt::ImageConversionFlags"), 1, "QPixmap", ""))
        for name, signature in (*header_pixmap_functions(code), *pixmap_functions):
            functions[name].add(signature)
        declared_types = {name: parameter_type(type_name, aliases) for type_name, name in TYPE_DECLARATION.findall(code)}
        for name, expression in PIXMAP_AUTO_DECLARATION.findall(code):
            if pixmap_expression(expression.strip(), pixmap_names, functions, declared_types, aliases):
                pixmap_names.add(name)
        for match in IMAGE_CALL.finditer(code):
            args = list(arguments(code, match.end(), ")"))
            if not args:
                continue
            line = physical_line(match.start(1))
            if match[1] == "copy":
                yield line, "copy("
            elif match[1] == "drawPixmap":
                if len(args) not in (2, 5) and not (
                    len(args) == 3 and whole_pixmap_coordinates(code, args, pixmap_names, functions, declared_types, aliases)
                ):
                    yield line, "drawPixmap(…, source rectangle)"
            elif len(args) >= 3:
                yield line, f"{match[1]}(…, source rectangle)"
        if ui_file in {"capture_session.cpp", "capture_session.h", "capture/capture_session.cpp", "capture/capture_session.h"}:
            for match in CAPTURE_SESSION_APIS.finditer(code):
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
        ("ui", 'QImage image; image.save("capture.png");', 1),
        ("ui", 'image->QImage::save(output, "PNG");', 1),
        ("ui", '#include "../internal/recording_backends.h"', 1),
        ("core", '#include "../ui/theme/snowair_icons.h"', 1),
        ("ui", "widget->setStyleSheet (\"color: red\");", 1),
        ("ui", "widget->setStyleSheet\n (theme);", 1),
        ("ui", 'widget.setProperty("styleSheet", QStringLiteral("color: red"));', 1),
        ("ui", 'widget.setProperty(\n /* name */ "styleSheet", theme);', 1),
        ("ui", 'widget.setProperty("style" /* name */ "Sheet", theme);', 1),
        ("ui", "/* // arch-guard: allow-dynamic-style */\nwidget->setStyleSheet(theme);", 2),
        ("ui", "// arch-guard: allow-dynamic-style\nwidget->setStyleSheet(a); other->setStyleSheet(b);", 2),
        ("ui", "LongImage stitcher; stitcher.append(frame);", 1),
    ]
    for layer, source, expected_line in fixtures:
        findings = list(violations(source, *rules[layer]))
        if not any(line == expected_line for line, _ in findings):
            sys.exit(f"Architecture guard missed {layer} fixture on line {expected_line}: {source}")
    for layer, target, options in (
        ("ui", "../../internal/recording_backends.h", {"ui_file": "widgets/canvas.cpp"}),
        ("core", "../../ui/theme/snowair_icons.h", {"core_file": "imaging/image_io.cpp"}),
    ):
        if not list(violations(f'#include "{target}"', *rules[layer], **options)):
            sys.exit(f"Architecture guard missed a nested relative include: {target}")
    if list(violations('painter.save(); painter.save(/* current state */);', *rules["ui"])):
        sys.exit("Architecture guard rejected saving painter state")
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
    for source in (
        "auto frame = capture.image. /* crop */ copy (region);",
        "QTimer samplingTimer;",
        "startTimer(interval);",
        "auto pixels = CoordinateMapper::toImagePixels(region, display, image.size());",
        "std::unique_ptr<VideoRecording> writer;",
    ):
        if not list(violations(source, *rules["ui"], ui_file="capture_session.cpp")):
            sys.exit(f"Architecture guard missed a capture session fixture: {source}")
    for path, source, expected_line in (
        ("widgets/capture_frame.cpp", "auto frame = image. /* crop */ copy(bounds);", 1),
        ("widgets/capture_frame.cpp", "auto frame = image.QImage /* base */ ::copy(bounds);", 1),
        ("widgets/capture_frame.cpp", "auto frame = QImage::copy(bounds);", 1),
        ("widgets/capture_frame.cpp", "using Copy = QImage (QImage::*)(const QRect&) const;\n"
         "auto crop = static_cast<Copy>(&QImage::copy);\n(image.*crop)(bounds);", 2),
        ("widgets/capture_frame.cpp", "using Bitmap = QImage;\nusing Copy = Bitmap (Bitmap::*)(const QRect&) const;\n"
         "auto crop = static_cast<Copy>(&Bitmap::copy);\n(image.*crop)(bounds);", 3),
        ("widgets/capture_frame.cpp", "auto frame = screenImage_.copy(crop);", 1),
        ("capture_session.cpp", "painter.drawImage(\n  QRect(0, 0, width, height), capture.image, sourcePixels);", 1),
        ("widgets/capture_frame.cpp", "painter.drawImage(x, y, image, sx, sy, sw, sh);", 1),
        ("widgets/capture_frame.cpp", "painter.drawPixmap(target, pixmap, source);", 1),
        ("widgets/capture_frame.cpp", "painter->QPainter::drawPixmap(target, pixmap, source);", 1),
        ("widgets/capture_frame.cpp", "QPainter::drawPixmap(target, pixmap, source);", 1),
        ("widgets/capture_frame.cpp", "using Blit = void (QPainter::*)(const QRect&, const QPixmap&, const QRect&);\n"
         "auto blit = static_cast<Blit>(& ::QPainter::drawPixmap);\n(painter.*blit)(target, pixmap, source);", 2),
        ("widgets/capture_frame.cpp", "typedef QPainter Painter;\n"
         "using Blit = void (Painter::*)(const QPoint&, const QPixmap&, const QRect&);\n"
         "auto blit = static_cast<Blit>(&Painter::drawPixmap);\n(painter.*blit)(target, pixmap, source);", 3),
        ("widgets/capture_frame.cpp", "void draw(QPainter& painter, const QPixmap& pm, const QRect& source) {\n"
         "    painter.QPainter::drawPixmap(QPoint{1, 2}, pm, source);\n}", 2),
        ("widgets/capture_frame.cpp", "QPixmap preview();\npainter.drawPixmap(target, pm, preview().rect());", 2),
        ("widgets/capture_frame.cpp", "painter.drawPixmap(x, y, pixmap, sx, sy, sw, sh);", 1),
        ("capture_session.cpp", "auto writer = createVideoRecording(format, size, fps); writer->add(frame, stamp);", 1),
        ("capture_session.cpp", "CaptureSession() : controller_(mode, region, bounds, fps, {\n"
         ".createRecording = createVideoRecording, }) {\nauto factory = &createVideoRecording;\n}", 3),
        ("capture_session.cpp", "Controller::Dependencies local{ .createRecording = createVideoRecording, };\n"
         "auto writer = local.createRecording(format, size, fps, false, false);\nwriter->add(frame, stamp);", 2),
        ("capture_session.cpp", "Controller::Dependencies deps{ .createRecording = createVideoRecording, };\n"
         "auto& [capture, overlap, scroll, make, mic, clock] = deps;\n"
         "auto writer = make(format, frame.size(), 6, false, false);\nwriter->add(frame, stamp);", 1),
        ("capture_session.cpp", "struct Holder { Store controller_;\n"
         "Holder() : controller_(0, 0, 0, 0, { .createRecording = createVideoRecording, }) {}\n"
         "void write(const QImage& frame) {\n"
         "auto& [capture, overlap, scroll, make, mic, clock] = controller_.deps;\n"
         "auto writer = make(RecordingFormat::Gif, frame.size(), 6, false, false);\nwriter->add(frame, 0);\n} };", 2),
        ("capture_session.cpp", "struct Holder { Store controller_;\n"
         "Holder() : controller_(0, 0, 0, 0, {{}, {}, {}, [](RecordingFormat, QSize size, int fps, bool, bool) {\n"
         "return std::make_unique<GifRecording>(size, fps); }}) {}\n"
         "void write(const QImage& frame) {\n"
         "auto& [capture, overlap, scroll, make, mic, clock] = controller_.deps;\n"
         "auto writer = make(RecordingFormat::Gif, frame.size(), 6, false, false);\nwriter->add(frame, 0);\n} };", 3),
    ):
        if not any(line == expected_line for line, _ in violations(source, *rules["ui"], ui_file=path)):
            sys.exit(f"Architecture guard missed {path} fixture on line {expected_line}: {source}")
    for path, source in (
        ("capture_session.cpp", "CaptureSession() : controller_(makeCaptureSessionController(mode, region, bounds, fps, {\n"
         ".capture = [this](QObject& ctx, auto done) { captureScreen(*screen_, ctx, false, done); },\n"
         "})) {}"),
        ("widgets/capture_frame.cpp", "using Fill = void (QPainter::*)(const QRect&, const QColor&);\n"
         "auto fill = static_cast<Fill>(&QPainter::fillRect);\n(painter.*fill)(target, color);"),
        ("widgets/capture_frame.cpp", "auto whole = static_cast<void (QPainter::*)(int, int, const QPixmap&)>"
         "(&QPainter::drawPixmap);\n(painter.*whole)(x, y, pixmap);"),
        ("widgets/capture_frame.cpp", "using Painter = QPainter;\n"
         "using Whole = void (Painter::*)(const QPoint&, const QPixmap&);\n"
         "Whole whole = &Painter::drawPixmap;\n(painter.*whole)(target, pixmap);"),
        ("widgets/capture_frame.cpp", "void (QPainter::*whole)(const QRect&, const QImage&) = &QPainter::drawImage;\n"
         "(painter.*whole)(target, image);"),
        ("widgets/capture_frame.cpp", "painter.drawImage(QRect(0, 0, width, height), image);"),
        ("widgets/capture_frame.cpp", "painter.drawPixmap(target, pixmap); painter.drawPixmap(x, y, w, h, pixmap);"),
        ("widgets/capture_frame.cpp", "void draw(QPainter& painter, int x, int y, const QPixmap& pm) {\n"
         "    painter.drawPixmap(x, y, pm); painter.QPainter::drawPixmap(0, 1, pm);\n}"),
        ("widgets/capture_frame.cpp", "painter.drawPixmap(x, y, QPixmap{size});"),
        ("widgets/capture_frame.cpp", "auto pm = QPixmap::fromImage(image); painter.drawPixmap(x, y, pm);"),
    ):
        if list(violations(source, *rules["ui"], ui_file=path)):
            sys.exit(f"Architecture guard rejected existing UI usage in {path}: {source}")
    with TemporaryDirectory() as directory:
        root = Path(directory) / "src"
        ui = root / "ui"
        ui.mkdir(parents=True)
        (ui / "icons.h").write_text(
            '#pragma once\n#include "icon_provider.h"\n'
            'namespace crop { QRect preview(); }\nnamespace other { QRect preview(); }\n',
            encoding="utf-8")
        (ui / "icon_provider.h").write_text(
            '#pragma once\n#include <QPixmap>\n#include "icons.h"\nnamespace icons {\n'
            'struct Icon {}; struct Crop {};\n'
            'QPixmap preview();\nauto trailing() -> QPixmap;\n'
            'QPixmap variant(Icon);\nQRect variant(Crop);\n}\n',
            encoding="utf-8")
        (ui / "unrelated.h").write_text("namespace other { QPixmap preview(); }\n", encoding="utf-8")
        path = ui / "preview.cpp"
        source = ('#include <QPainter>\n#include "icons.h"\n'
                  'void paint(QPainter& painter, int x, int y, const QRect& target) {\n'
                  'painter.drawPixmap(x, y, icons::preview());\n'
                  'const auto preview = icons::preview();\n'
                  'painter.drawPixmap(x, y, preview);\n'
                  'painter.drawPixmap(target, preview, crop::preview());\n'
                  'painter.drawPixmap(target, preview, other::preview());\n'
                  'painter.drawPixmap(x, y, icons::trailing());\n'
                  'auto trailing = icons::trailing();\npainter.drawPixmap(x, y, trailing);\n'
                  'painter.drawPixmap(x, y, icons::variant(icons::Icon{}));\n'
                  'icons::Crop cropTag{};\npainter.drawPixmap(target, preview, icons::variant(cropTag));\n'
                  'painter.drawPixmap(target, preview, icons::variant(icons::Crop{}));\n'
                  'auto full = icons::variant(icons::Icon{});\npainter.drawPixmap(x, y, full);\n'
                  'auto selectedArea = icons::variant(cropTag);\npainter.drawPixmap(target, preview, selectedArea);\n}\n')
        path.write_text(source, encoding="utf-8")
        functions = included_pixmap_functions(path, root)
        findings = list(violations(source, *rules["ui"], ui_file=path.name, pixmap_functions=functions))
        if findings != [(line, "drawPixmap(…, source rectangle)") for line in (7, 8, 14, 15, 19)]:
            sys.exit(f"Architecture guard misclassified an included pixmap call: {findings}")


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
            ui_file = path.relative_to(args.source_root / "ui").as_posix() if layer == "ui" else None
            core_file = path.relative_to(args.source_root / "core").as_posix() if layer == "core" else None
            pixmap_functions = (
                included_pixmap_functions(path, args.source_root)
                if ui_file and "drawPixmap" in LINE_SPLICE.sub("", source) else ()
            )
            for line, usage in violations(
                source, *rule, theme_manager=theme_manager, ui_file=ui_file, core_file=core_file,
                pixmap_functions=pixmap_functions
            ):
                findings.append(f"{relative}:{line}: {usage}")
if findings:
    sys.exit("Architecture boundary violations:\n" + "\n".join(findings))
