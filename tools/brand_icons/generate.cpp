#include <QBuffer>
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QPainter>
#include <QSvgRenderer>

#include <iterator>

namespace {

constexpr int appSizes[] = {256, 128, 64, 48, 32, 24, 16};
constexpr int traySizes[] = {16, 24, 32, 36, 44, 64};
constexpr char trayDot[] = "  <circle cx=\"17.5\" cy=\"2.5\" r=\"2\" fill=\"#FF5500\"/>\n";

void write(const QString& path, const QByteArray& data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush()) {
        qFatal("Cannot write %s: %s", qPrintable(path), qPrintable(file.errorString()));
    }
}

QImage render(const QByteArray& svg, int size)
{
    const int samples = size <= 64 ? 4 : 1;
    QImage image(size * samples, size * samples, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) qFatal("Cannot render icon SVG");
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter);
    painter.end();
    return image.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QByteArray encode(const QImage& image, const char* format)
{
    QByteArray data;
    QBuffer buffer(&data);
    if (!image.save(&buffer, format)) qFatal("Cannot encode %s frame", format);
    return data;
}

QByteArray smallAppSvg(const QDomDocument& master, int size)
{
    auto small = master.cloneNode(true).toDocument();
    const auto corners = small.documentElement().firstChildElement("defs").firstChildElement("g");
    // The two strokes' straight segments sit on x = y = 271 and 318 in the master.
    // Center them on different device pixels at 16 and 24 px.
    const auto align = [size](QDomElement path, int center) {
        const qreal pixel = center * size / 1254.0;
        const qreal offset = (int(pixel) + 0.5) * 1254 / size - center;
        path.setAttribute("transform", QStringLiteral("translate(%1 %1)").arg(offset));
    };
    align(corners.firstChildElement("path"), 271);
    align(corners.lastChildElement("path"), 318);
    return small.toByteArray();
}

QString traySvg(const QDomDocument& master, const QString& ink, bool active)
{
    const auto root = master.documentElement();
    const auto corners = root.firstChildElement("defs").firstChildElement("g");
    const auto innerCorner = corners.lastChildElement("path").attribute("d");
    const auto opposite = root.lastChildElement("use").attribute("transform");
    const auto z = root.firstChildElement("path").attribute("d").simplified();

    // Fit the 410-unit Z to 9.4 units and move the inner corners to the tray's outer inset.
    return QStringLiteral(R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="20" height="20" viewBox="0 0 20 20">
  <g transform="translate(10 10) scale(%1) translate(-627 -627)">
    <path d="%2" fill="%3"/>
    <g fill="none" stroke="%3" stroke-width="%4" stroke-linecap="round">
      <path d="%5" transform="translate(-45 -45)"/>
      <path d="%5" transform="%6 translate(-45 -45)"/>
    </g>
  </g>
%7</svg>
)svg").arg(QString::number(9.4 / 410, 'g', 9), z, ink, QString::number(1.75 * 410 / 9.4, 'g', 9),
        innerCorner, opposite, active ? QString::fromLatin1(trayDot) : QString{});
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    const QDir resources(app.arguments().at(1));
    QFile source(resources.filePath("icons/app/zi-snap.svg"));
    if (!source.open(QIODevice::ReadOnly)) qFatal("Cannot read %s", qPrintable(source.fileName()));
    const QByteArray masterSvg = source.readAll();
    QDomDocument master;
    if (!master.setContent(masterSvg)) qFatal("Cannot parse %s", qPrintable(source.fileName()));

    QMap<int, QByteArray> appPng;
    QByteArray ico, icoFrames;
    QDataStream icoHeader(&ico, QIODevice::WriteOnly);
    icoHeader.setByteOrder(QDataStream::LittleEndian);
    icoHeader << quint16(0) << quint16(1) << quint16(std::size(appSizes));
    for (const int size : appSizes) {
        const QImage image = render(size <= 24 ? smallAppSvg(master, size) : masterSvg, size);
        const QByteArray png = encode(image, "PNG");
        appPng.insert(size, png);
        write(resources.filePath(QStringLiteral("icons/app/icon-%1.png").arg(size)), png);

        // Keep the existing PNG at 256 and the Qt ICO writer's DIB at smaller sizes.
        // A single-frame ICO has a 6-byte header and a 16-byte directory entry.
        const QByteArray frame = size == 256 ? png : encode(image, "ICO").mid(22);
        icoHeader << quint8(size % 256) << quint8(size % 256) << quint8(0) << quint8(0)
                  << quint16(1) << quint16(32) << quint32(frame.size())
                  << quint32(6 + 16 * std::size(appSizes) + icoFrames.size());
        icoFrames += frame;
    }
    write(resources.filePath("ZiSnap.ico"), ico + icoFrames);

    for (const int size : {512, 1024}) appPng.insert(size, encode(render(masterSvg, size), "PNG"));
    constexpr struct { const char* type; int size; } icnsSlots[] = {
        {"icp4", 16}, {"icp5", 32}, {"icp6", 64}, {"ic07", 128}, {"ic08", 256}, {"ic09", 512},
        {"ic10", 1024}, {"ic11", 32}, {"ic12", 64}, {"ic13", 256}, {"ic14", 512},
    };
    QByteArray icns;
    QDataStream icnsStream(&icns, QIODevice::WriteOnly);
    icnsStream.writeRawData("icns", 4);
    icnsStream << quint32(0);
    for (const auto& [type, size] : icnsSlots) {
        const auto& png = appPng[size];
        icnsStream.writeRawData(type, 4);
        icnsStream << quint32(8 + png.size());
        icnsStream.writeRawData(png.constData(), png.size());
    }
    icnsStream.device()->seek(4);
    icnsStream << quint32(icns.size());
    write(resources.filePath("ZiSnap.icns"), icns);

    const QDir tray(resources.filePath("icons/tray"));
    for (const bool active : {false, true}) {
        const QString suffix = active ? "-accent" : "";
        write(tray.filePath(active ? "tray-accent.svg" : "tray-template.svg"),
              traySvg(master, "currentColor", active).toUtf8());
        for (const QString theme : {QStringLiteral("light"), QStringLiteral("dark")}) {
            const auto svg = traySvg(master, theme == "light" ? "#121926" : "#fdfdfe", active).toUtf8();
            for (const int size : traySizes) {
                write(tray.filePath(QStringLiteral("tray-%1%2-%3.png").arg(theme, suffix).arg(size)),
                      encode(render(svg, size), "PNG"));
            }
        }
    }
    const auto mask = traySvg(master, "#000000", false).toUtf8();
    write(tray.filePath("ZiSnapTemplate.png"), encode(render(mask, 22), "PNG"));
    write(tray.filePath("ZiSnapTemplate@2x.png"), encode(render(mask, 44), "PNG"));
}
