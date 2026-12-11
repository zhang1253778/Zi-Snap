// Ported from SnowAir Native/Src/Export/PdfWriter.cpp, Apache-2.0.
#include "document_writers.h"

#include <QIODevice>

namespace {
QByteArray number(qint64 value) { return QByteArray::number(value); }
}

bool DocumentWriters::pdf(QIODevice& output, const QList<Page>& pages)
{
    bool ok = true;
    const auto write = [&](QByteArrayView bytes) {
        if (ok) ok = output.write(bytes.data(), bytes.size()) == bytes.size();
    };
    const auto count = pages.size();
    const auto objectCount = 2 + count * 3;
    QList<qint64> offsets(objectCount + 1, 0);
    const auto begin = [&](qsizetype id) {
        offsets[id] = output.pos();
        write(number(id) + " 0 obj\n");
    };
    write("%PDF-1.4\n%\xe2\xe3\xcf\xd3\n");
    begin(1);
    write("<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    begin(2);
    write("<< /Type /Pages /Count " + number(count) + " /Kids [");
    for (qsizetype i = 0; i < count; ++i) write(number(3 + i * 3) + " 0 R ");
    write("] >>\nendobj\n");

    for (qsizetype index = 0; index < count; ++index) {
        const auto& page = pages[index];
        const auto id = 3 + index * 3;
        const auto width = QByteArray::number(page.size.width() * 0.75, 'f', 2);
        const auto height = QByteArray::number(page.size.height() * 0.75, 'f', 2);
        begin(id);
        write("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + width + " " + height + "]"
            " /Resources << /XObject << /Im0 " + number(id + 2) + " 0 R >> >>"
            " /Contents " + number(id + 1) + " 0 R >>\nendobj\n");
        const QByteArray commands = "q\n" + width + " 0 0 " + height + " 0 0 cm\n/Im0 Do\nQ\n";
        begin(id + 1);
        write("<< /Length " + number(commands.size()) + " >>\nstream\n" + commands + "endstream\nendobj\n");
        begin(id + 2);
        write("<< /Type /XObject /Subtype /Image /Width " + number(page.size.width()) +
            " /Height " + number(page.size.height()) + " /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length " +
            number(page.jpeg.size()) + " >>\nstream\n");
        write(page.jpeg);
        write("\nendstream\nendobj\n");
    }

    const auto xref = output.pos();
    if (xref >= 10'000'000'000LL) return false;
    write("xref\n0 " + number(objectCount + 1) + "\n0000000000 65535 f \n");
    for (qsizetype i = 1; i <= objectCount; ++i) write(number(offsets[i]).rightJustified(10, '0') + " 00000 n \n");
    write("trailer\n<< /Size " + number(objectCount + 1) + " /Root 1 0 R >>\nstartxref\n" + number(xref) + "\n%%EOF\n");
    return ok;
}
