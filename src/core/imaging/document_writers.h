#pragma once

#include <QByteArray>
#include <QList>
#include <QSize>

class QIODevice;

namespace DocumentWriters {

struct Page { QByteArray jpeg; QSize size; };
bool pdf(QIODevice& output, const QList<Page>& pages);
bool pptx(QIODevice& output, const QList<Page>& pages);

} // namespace DocumentWriters
