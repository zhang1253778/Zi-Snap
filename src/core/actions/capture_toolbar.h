#pragma once

#include "annotation/capture_annotation.h"

#include <QList>
#include <QStringList>

#include <array>
#include <optional>

namespace CaptureToolbar {

enum class Theme { Follow, Light, Dark, Custom };
enum class Kind { Screenshot = 0, Recording = 1, Demo = 2, Pin = 3, Count = 4 };

struct Appearance {
    int size = 1;
    Theme theme = Theme::Follow;
    QColor background = Qt::white;
    QColor foreground = QColor("#515151");
    QColor accent = QColor("#34c759");
    bool operator==(const Appearance&) const = default;
};

enum class Item {
    Rectangle, Arrow, Line, Pen, Text, Number, Mosaic, Watermark, Eraser, Undo, Record, Pin, Ocr, Translate, Long,
    Editor, Divider, Save, Cancel, Copy,
    PinShadow, PinOpacity, PinDone, ClearAnnotations, Laser, Whiteboard, MouseThrough,
    Count
};

struct Entry {
    Item id;
    QString key;
    QString name;
    wchar_t glyph;
    std::optional<AnnotationTool> annotation = std::nullopt;
    bool screenshotOnly = false;
    std::optional<Item> parentSlot = std::nullopt;
};

using Layout = QList<Item>;

const std::array<Entry, int(Item::Count)>& entries();
const Entry& entry(Item item);
const Entry* find(const QString& key);
Layout subTools(Item slot);
bool allowed(Item item, Kind kind);
bool required(Item item, Kind kind = Kind::Screenshot);
Layout defaults();
Layout defaults(Kind kind);
QString kindName(Kind kind);
Layout decode(const QStringList& keys, Kind kind = Kind::Screenshot);
QStringList encode(const Layout& layout);
Layout moved(Layout layout, Item item, qsizetype position, Kind kind = Kind::Screenshot);

}
