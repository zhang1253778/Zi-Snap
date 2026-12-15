#include "capture_toolbar.h"

#include "action_registry.h"

#include <algorithm>

const std::array<CaptureToolbar::Entry, int(CaptureToolbar::Item::Count)>& CaptureToolbar::entries()
{
    using T = AnnotationTool;
    static const std::array<Entry, int(Item::Count)> items{{
        {Item::Rectangle, QStringLiteral("rectangle"), QStringLiteral("矩形"), L'\ue632', T::Rectangle},
        {Item::Arrow, QStringLiteral("arrow"), QStringLiteral("箭头"), L'\ue637', T::Arrow},
        {Item::Line, QStringLiteral("line"), QStringLiteral("标注"), L'\ue60d', T::Line, false, Item::Arrow},
        {Item::Pen, QStringLiteral("pen"), QStringLiteral("画笔"), L'\ue61a', T::Pen},
        {Item::Text, QStringLiteral("text"), QStringLiteral("文字"), L'\ue622', T::Text},
        {Item::Number, QStringLiteral("number"), QStringLiteral("编号"), L'\ue618', T::Number},
        {Item::Mosaic, QStringLiteral("mosaic"), QStringLiteral("马赛克"), L'\ue628', T::Mosaic},
        {Item::Watermark, QStringLiteral("watermark"), QStringLiteral("水印"), L'\ue60e', T::Watermark, true, Item::Mosaic},
        {Item::Eraser, QStringLiteral("eraser"), QStringLiteral("橡皮擦"), L'\ue606', T::Eraser},
        {Item::Undo, QStringLiteral("undo"), QStringLiteral("撤销"), L'\ue63f'},
        {Item::Record, QStringLiteral("record"), ActionRegistry::info(ActionId::Recording).name, L'\ue630'},
        {Item::Pin, QStringLiteral("pin"), QStringLiteral("贴图"), L'\ue612'},
        {Item::Ocr, QStringLiteral("ocr"), QStringLiteral("OCR 文字识别"), L'\ue61d'},
        {Item::Translate, QStringLiteral("translate"), QStringLiteral("截图翻译"), L'\ue631'},
        {Item::Long, QStringLiteral("long"), ActionRegistry::info(ActionId::LongCapture).name, L'\ue608'},
        {Item::Editor, QStringLiteral("editor"), QStringLiteral("在图片编辑器中打开"), L'\ue675'},
        {Item::Divider, QStringLiteral("divider"), QStringLiteral("分隔线"), L'|'},
        {Item::Save, QStringLiteral("save"), QStringLiteral("保存图片"), L'\ue635'},
        {Item::Cancel, QStringLiteral("cancel"), QStringLiteral("取消截图"), L'\ue624'},
        {Item::Copy, QStringLiteral("copy"), QStringLiteral("复制图片"), L'\ue647'},
        {Item::PinShadow, QStringLiteral("pinShadow"), QStringLiteral("显示阴影"), L'\ue61b'},
        {Item::PinOpacity, QStringLiteral("pinOpacity"), QStringLiteral("调整不透明度"), L'\ue66b'},
        {Item::PinDone, QStringLiteral("pinDone"), QStringLiteral("完成标注"), L'\ue616'},
        {Item::ClearAnnotations, QStringLiteral("clearAnnotations"), QStringLiteral("清空标注"), L'\ue60a'},
        {Item::Laser, QStringLiteral("laser"), QStringLiteral("激光笔"), L'\ue619'},
        {Item::Whiteboard, QStringLiteral("whiteboard"), QStringLiteral("白板 / 黑板"), L'\ue696'},
        {Item::MouseThrough, QStringLiteral("mouseThrough"), QStringLiteral("鼠标穿透"), L'\ue634'},
    }};
    return items;
}

const CaptureToolbar::Entry& CaptureToolbar::entry(Item item)
{
    return entries().at(int(item));
}

const CaptureToolbar::Entry* CaptureToolbar::find(const QString& key)
{
    const auto& items = entries();
    const auto item = std::ranges::find(items, key, &Entry::key);
    return item == items.end() ? nullptr : &*item;
}

CaptureToolbar::Layout CaptureToolbar::subTools(Item slot)
{
    Layout tools;
    for (const auto& tool : entries()) {
        if (tool.parentSlot == slot) tools.append(tool.id);
    }
    if (!tools.isEmpty()) tools.prepend(slot);
    return tools;
}

bool CaptureToolbar::allowed(Item item, Kind kind)
{
    const auto pool = defaults(kind);
    if (pool.contains(item)) return true;
    const auto& data = entry(item);
    return data.parentSlot && pool.contains(*data.parentSlot);
}

bool CaptureToolbar::required(Item item, Kind kind)
{
    switch (kind) {
    case Kind::Screenshot:
    case Kind::Demo:
        return item == Item::Cancel || item == Item::Copy;
    case Kind::Pin:
        return item == Item::Cancel || item == Item::PinDone;
    case Kind::Recording:
        return false;
    case Kind::Count:
        break;
    }
    return item == Item::Cancel || item == Item::Copy;
}

CaptureToolbar::Layout CaptureToolbar::defaults()
{
    return {Item::Rectangle, Item::Arrow, Item::Pen, Item::Text, Item::Number, Item::Mosaic,
            Item::Eraser, Item::Undo, Item::Record, Item::Pin, Item::Ocr, Item::Translate,
            Item::Long, Item::Editor, Item::Divider, Item::Save, Item::Cancel, Item::Copy};
}

CaptureToolbar::Layout CaptureToolbar::defaults(Kind kind)
{
    switch (kind) {
    case Kind::Screenshot:
        return defaults();
    case Kind::Recording:
        return {Item::Rectangle, Item::Arrow, Item::Pen, Item::Text, Item::Number, Item::Mosaic,
                Item::Eraser, Item::Divider, Item::Undo, Item::ClearAnnotations};
    case Kind::Demo:
        return {Item::Rectangle, Item::Arrow, Item::Pen, Item::Text, Item::Number, Item::Mosaic,
                Item::Eraser, Item::Undo, Item::Laser, Item::Whiteboard, Item::MouseThrough,
                Item::Divider, Item::ClearAnnotations, Item::Cancel, Item::Copy};
    case Kind::Pin:
        return {Item::PinShadow, Item::PinOpacity, Item::Divider, Item::Rectangle, Item::Arrow,
                Item::Pen, Item::Text, Item::Number, Item::Mosaic, Item::Eraser, Item::Undo,
                Item::Cancel, Item::PinDone};
    case Kind::Count:
        break;
    }
    return defaults();
}

QString CaptureToolbar::kindName(Kind kind)
{
    switch (kind) {
    case Kind::Screenshot: return QStringLiteral("截图工具栏");
    case Kind::Recording:  return QStringLiteral("录屏工具栏");
    case Kind::Demo:       return QStringLiteral("演示工具栏");
    case Kind::Pin:        return QStringLiteral("贴图工具栏");
    case Kind::Count:      break;
    }
    return QStringLiteral("截图工具栏");
}

CaptureToolbar::Layout CaptureToolbar::decode(const QStringList& keys, Kind kind)
{
    Layout layout;
    const auto pool = defaults(kind);
    for (const auto& key : keys) {
        const auto* item = find(key);
        if (!item) continue;
        if (item->parentSlot && keys.contains(entry(*item->parentSlot).key)) continue;
        const auto slot = item->parentSlot.value_or(item->id);
        if (!pool.contains(slot)) continue;
        if (!layout.contains(slot)) layout.append(slot);
    }
    for (const auto id : pool) {
        if (required(id, kind) && !layout.contains(id)) layout.append(id);
    }
    return layout;
}

QStringList CaptureToolbar::encode(const Layout& layout)
{
    QStringList keys;
    for (const auto item : layout) keys.append(entry(item).key);
    return keys;
}

CaptureToolbar::Layout CaptureToolbar::moved(Layout layout, Item item, qsizetype position, Kind kind)
{
    if (position < 0 && required(item, kind)) return layout;
    layout.removeAll(item);
    if (position >= 0) layout.insert(qMin(position, layout.size()), item);
    return layout;
}
