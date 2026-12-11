#pragma once

#include <memory>

class ClipboardHistory;
class QObject;

std::unique_ptr<QObject> monitorClipboard(ClipboardHistory& history);
