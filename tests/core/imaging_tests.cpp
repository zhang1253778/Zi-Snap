#include "annotation/annotation_document.h"
#include "config/capture_history.h"
#include "config/capture_preferences.h"
#include "imaging/collage_document.h"
#include "imaging/coordinate_mapper.h"
#include "imaging/export_service.h"
#include "imaging/image_edit_document.h"
#include "imaging/image_io.h"
#include "vision/qrcode_service.h"
#include "support/core_test_base.h"
#include "support/qr_fixtures.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

namespace {

using namespace TestSupport;

class CoreImagingTests final : public CoreTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initCoreTestCase(QStringLiteral("ZiSnapCoreImagingTests")); }
    void init() { resetCoreTestState(); }


    void finishesCapturesWithTheConfiguredClipboardPayload_data()
    {
        QTest::addColumn<int>("action");
        QTest::newRow("copy image") << 0;
        QTest::newRow("save and copy image") << 1;
        QTest::newRow("save and copy file") << 2;
    }
    void finishesCapturesWithTheConfiguredClipboardPayload()
    {
        QFETCH(int, action);
        QTemporaryDir directory;
        CapturePreferences preferences;
        preferences.finishAction = CapturePreferences::FinishAction(action);
        preferences.output(CaptureOutputKind::Screenshot) = {directory.path(), QStringLiteral("result"), -1};
        QImage image(40, 30, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(ExportService::finishCapture(image, preferences, {.cornerRadius = 6}));
        const auto* clipboard = QGuiApplication::clipboard()->mimeData();
        if (action == 0) {
            QVERIFY(QDir(directory.path()).entryList(QDir::Files).isEmpty());
            QVERIFY(savedCaptures().isEmpty());
        } else {
            const auto path = directory.filePath(QStringLiteral("result.png"));
            QVERIFY(QFileInfo::exists(path));
            QCOMPARE(savedCaptures().first().path, path);
            QCOMPARE(ImageIO::read(path).pixelColor(0, 0).alpha(), 0);
            if (action == 2) QCOMPARE(clipboard->urls(), QList<QUrl>{QUrl::fromLocalFile(path)});
        }
        if (action != 2) {
            QCOMPARE(QGuiApplication::clipboard()->image().size(), image.size());
            QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0).alpha(), 0);
        }
    }
    void invalidatesCollageSamplingOnlyWhenTheDocumentChanges()
    {
        CollageDocument document;
        QImage image(80, 50, QImage::Format_RGB32);
        image.fill(Qt::red);
        const auto id = document.add({{"test", image}});
        const auto& base = document.annotationBase();
        QVERIFY(base.isNull());
        document.prepareAnnotationBase();
        const auto key = base.cacheKey();
        document.prepareAnnotationBase();
        QCOMPARE(base.cacheKey(), key);
        image.fill(Qt::blue);
        QVERIFY(document.replace(id, {"test", image}));
        QVERIFY(base.isNull());
        document.prepareAnnotationBase();
        QCOMPARE(base.pixelColor(base.rect().center()), QColor(Qt::blue));
        QVERIFY(document.undo());
        QVERIFY(base.isNull());
        document.prepareAnnotationBase();
        QCOMPARE(base.pixelColor(base.rect().center()), QColor(Qt::red));
        QVERIFY(document.redo());
        QVERIFY(base.isNull());
        document.prepareAnnotationBase();
        document.beginMove();
        document.previewMove({id}, {10, 0});
        QVERIFY(base.isNull());
        document.finishMove();
    }

    void laysOutAndComposesCollageLayers()
    {
        CollageDocument document;
        auto properties = document.properties();
        properties.size = QSize(220, 100);
        properties.margin = 8;
        properties.gap = 12;
        properties.background = Qt::transparent;
        document.setProperties(properties);
        document.setLayout(CollageDocument::Layout::Horizontal);
        QImage red(32, 32, QImage::Format_RGB32);
        red.fill(Qt::red);
        QImage blue(32, 32, QImage::Format_RGB32);
        blue.fill(Qt::blue);
        const auto first = document.add({{QStringLiteral("red.png"), red}, {QStringLiteral("blue.png"), blue}});
        const auto second = document.layers().last().id;
        QCOMPARE(document.layer(first).bounds, QRectF(14, 8, 84, 84));
        QCOMPARE(document.layer(second).bounds, QRectF(122, 8, 84, 84));
        const auto arranged = document.render();
        QCOMPARE(arranged.size(), properties.size);
        QCOMPARE(arranged.pixelColor(56, 50), QColor(Qt::red));
        QCOMPARE(arranged.pixelColor(164, 50), QColor(Qt::blue));
        QCOMPARE(arranged.pixelColor(110, 50).alpha(), 0);

        document.reorder({second, first});
        QCOMPARE(document.render().pixelColor(56, 50), QColor(Qt::blue));
        document.setLayerBounds(first, QRectF(14, 8, 84, 84));
        QCOMPARE(document.layout(), CollageDocument::Layout::Free);
        QCOMPARE(document.layerAt(QPointF(56, 50)), std::optional(second));
        document.reorder({first, second});
        QCOMPARE(document.layerAt(QPointF(56, 50)), std::optional(first));
        QCOMPARE(document.render().pixelColor(56, 50), QColor(Qt::red));
        document.remove({second});
        document.setLayerBounds(first, QRectF(-20, -10, 60, 60));
        QCOMPARE(document.layer(first).bounds, QRectF(0, 0, 60, 60));
        properties.radius = 14;
        document.setProperties(properties);
        const auto rounded = document.render();
        QCOMPARE(rounded.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(rounded.pixelColor(30, 30), QColor(Qt::red));
    }
    void arrangesOnlyMarqueeLayersAndReplacesInPlace()
    {
        using Layout = CollageDocument::Layout;
        CollageDocument document;
        auto properties = document.properties();
        properties.size = QSize(400, 300);
        document.setProperties(properties);
        QImage red(50, 50, QImage::Format_RGB32);
        red.fill(Qt::red);
        document.add({{QStringLiteral("a"), red}, {QStringLiteral("b"), red}, {QStringLiteral("c"), red}});
        const auto a = document.layers()[0].id;
        const auto b = document.layers()[1].id;
        const auto c = document.layers()[2].id;
        document.setLayerBounds(a, QRectF(12, 12, 50, 50));
        document.setLayerBounds(b, QRectF(82, 64, 50, 50));
        const auto other = QRectF(260, 180, 50, 50);
        document.setLayerBounds(c, other);

        const auto selection = document.layersIn(QRectF(0, 0, 150, 125));
        QCOMPARE(selection, (QSet<quint64>{a, b}));
        const auto original = document.layers();
        document.setLayout(Layout::Horizontal, selection);
        QCOMPARE(document.layer(c).bounds, other);
        QCOMPARE(document.layer(a).bounds.center().y(), document.layer(b).bounds.center().y());
        const auto slot = document.layer(a).bounds;
        QVERIFY(document.undo());
        QCOMPARE(document.layers(), original);
        QVERIFY(document.redo());
        QCOMPARE(document.layer(a).bounds, slot);

        QImage green(120, 40, QImage::Format_RGB32);
        green.fill(Qt::green);
        QVERIFY(document.replace(a, {QStringLiteral("replacement"), green}));
        QCOMPARE(document.layer(a).bounds, slot);
        QCOMPARE(document.layers().size(), 3);
        QCOMPARE(document.render().pixelColor(slot.center().toPoint()), QColor(Qt::green));
        QVERIFY(document.undo());
        QCOMPARE(document.layer(a).asset.image, red);
        QCOMPARE(document.layer(a).bounds, slot);
        QVERIFY(document.redo());
        QCOMPARE(document.layer(a).asset.image, green);
    }
    void growsEachUnlockedAxisAndUndoesAnEntireMove()
    {
        CollageDocument document;
        auto properties = document.properties();
        properties.margin = 10;
        properties.gap = 6;
        document.setProperties(properties);
        document.setLayout(CollageDocument::Layout::Horizontal);
        QImage image(80, 40, QImage::Format_RGB32);
        image.fill(Qt::red);
        document.add({{QStringLiteral("a"), image}, {QStringLiteral("b"), image}});
        QCOMPARE(document.render().size(), QSize(186, 60));
        properties.size.setWidth(200);
        document.setProperties(properties);
        QCOMPARE(document.canvasRect().width(), 200);
        document.setLayout(CollageDocument::Layout::Free);
        const auto board = document.canvasRect();
        const auto id = document.layers().first().id;
        const auto original = document.layers();
        document.beginMove();
        document.previewMove({id}, QPointF(-500, 100));
        document.previewMove({id}, QPointF(-500, -150));
        document.finishMove();
        QCOMPARE(document.layer(id).bounds.topLeft(), QPointF(0, original.first().bounds.top() - 150));
        QCOMPARE(document.canvasRect().width(), 200);
        QVERIFY(document.canvasRect().top() < board.top());
        QVERIFY(document.canvasRect().height() > board.height());
        QCOMPARE(document.render().pixelColor((document.layer(id).bounds.center() - document.canvasRect().topLeft()).toPoint()),
                 QColor(Qt::red));
        const auto moved = document.canvasRect();
        QVERIFY(document.undo());
        QCOMPARE(document.layers(), original);
        QCOMPARE(document.canvasRect(), board);
        QVERIFY(document.redo());
        QCOMPARE(document.canvasRect(), moved);
        QVERIFY(document.undo());
        properties.background = Qt::blue;
        document.setProperties(properties);
        QVERIFY(!document.canRedo());
    }
    void splitsCollageLayerAndUndoesCleanly()
    {
        QImage img(100, 60, QImage::Format_RGB32);
        img.fill(Qt::red);
        CollageDocument doc;
        const auto id = doc.add({{QStringLiteral("a.png"), img}});
        QCOMPARE(doc.layers().size(), 1);
        const auto created = doc.splitLayer(id, true);
        QVERIFY(created.has_value());
        QCOMPARE(doc.layers().size(), 2);
        QVERIFY(doc.undo());
        QCOMPARE(doc.layers().size(), 1);
        QVERIFY(doc.redo());
        QCOMPARE(doc.layers().size(), 2);
    }
    void locksCollageLayoutAndAppliesCustomGridRowsCols()
    {
        QImage img(40, 40, QImage::Format_RGB32);
        img.fill(Qt::green);
        CollageDocument doc;
        doc.add({{QStringLiteral("1.png"), img}, {QStringLiteral("2.png"), img},
                 {QStringLiteral("3.png"), img}, {QStringLiteral("4.png"), img}});
        auto props = doc.properties();
        props.gridCols = 4;
        props.gridRows = 1;
        doc.setProperties(props);
        // All 4 tiles should sit on the same row.
        QCOMPARE(qRound(doc.layers()[0].bounds.y()), qRound(doc.layers()[3].bounds.y()));
        QVERIFY(doc.layers()[3].bounds.x() > doc.layers()[0].bounds.x());

        props.layoutLocked = true;
        doc.setProperties(props);
        const auto id0 = doc.layers()[0].id;
        QVERIFY(!doc.splitLayer(id0, true).has_value());
        const auto before = doc.layers()[0].bounds;
        doc.setLayerBounds(id0, before.translated(50, 50));
        QCOMPARE(doc.layers()[0].bounds, before);
        QVERIFY(doc.undo());
        QVERIFY(!doc.properties().layoutLocked);
    }
    void decodesMultipleQrCodesFromPaddedGrayscaleRows()
    {
        QImage image(513, 330, QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(16, 24), QrFixtures::web);
        QrFixtures::draw(image, QPoint(280, 26), QrFixtures::chinese);
        QrFixtures::draw(image, QPoint(20, 190), QrFixtures::fileUrl);
        QrFixtures::draw(image, QPoint(280, 190), QrFixtures::credentialsUrl);
        const auto gray = image.convertToFormat(QImage::Format_Grayscale8);
        QVERIFY(gray.bytesPerLine() > gray.width());

        QHash<QString, QUrl> urls;
        const auto results = QrCodeService::decode(gray);
        QCOMPARE(results.size(), 4);
        for (const auto& result : results) {
            QCOMPARE(result.corners.size(), 4);
            QVERIFY(!result.bounds.isEmpty());
            QCOMPARE(result.isHttpUrl(), result.text == QrFixtures::webText);
            urls.insert(result.text, result.httpUrl);
        }
        QCOMPARE(urls[QrFixtures::webText], QUrl(QrFixtures::webText));
        QVERIFY(urls.contains(QrFixtures::chineseText));
        QVERIFY(urls.contains(QrFixtures::fileUrlText));
        QVERIFY(urls.contains(QrFixtures::credentialsUrlText));
    }
    void mapsQrCornersToOriginalPixels_data()
    {
        QTest::addColumn<int>("width");
        QTest::newRow("2x DPR") << 640;
        QTest::newRow("2x DPR with large scan downsampled") << 5300;
    }
    void mapsQrCornersToOriginalPixels()
    {
        QFETCH(int, width);
        QImage image(width, 600, QImage::Format_RGB32);
        image.fill(Qt::white);
        const QPoint origin(320, 165);
        constexpr int cell = 8;
        QrFixtures::draw(image, origin, QrFixtures::web, cell);
        image.setDevicePixelRatio(2);
        const QRect region(101, 59, width - 150, 512);
        const auto results = QrCodeService::decode(image, region);
        QCOMPARE(results.size(), 1);
        const auto& result = results.front();
        QCOMPARE(result.text, QrFixtures::webText);
        const QPointF topLeft = origin + QPoint(cell, cell);
        const QPointF bottomRight = origin + QPoint(26 * cell, 26 * cell);
        QVERIFY(QLineF(result.corners.front(), topLeft).length() < 5);
        QVERIFY(QLineF(result.corners[2], bottomRight).length() < 5);
        QCOMPARE(result.bounds, result.corners.boundingRect());
        QVERIFY(QrCodeService::decode(image, QRect(15, 16, 120, 130)).isEmpty());
    }
    void ignoresEmptyAndDamagedQrImages()
    {
        QVERIFY(QrCodeService::decode({}).isEmpty());
        QImage image(180, 180, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(QrCodeService::decode(image).isEmpty());
        QrFixtures::draw(image, QPoint(20, 20), QrFixtures::web);
        {
            QPainter painter(&image);
            painter.fillRect(QRect(20, 20, 110, 39), Qt::white);
        }
        QVERIFY(QrCodeService::decode(image).isEmpty());
    }
    void findsSmallQrCodesInLongImagesWithoutRepeatingBandHits()
    {
        QImage image(460, 11500, QImage::Format_RGB32);
        image.fill(Qt::white);
        QrFixtures::draw(image, QPoint(45, 3260), QrFixtures::web, 3);
        QrFixtures::draw(image, QPoint(45, 10800), QrFixtures::web, 3);

        const auto results = QrCodeService::decode(image);
        QCOMPARE(results.size(), 2);
        for (const auto& result : results) QCOMPARE(result.text, QrFixtures::webText);
        QCOMPARE(qRound(results[0].bounds.top()), 3263);
        QCOMPARE(qRound(results[1].bounds.top()), 10803);
    }
    void qrScanDropsOldGenerationAndCoalescesDebouncedRequests()
    {
        QImage first(180, 180, QImage::Format_RGB32);
        QImage latest(180, 180, QImage::Format_RGB32);
        first.fill(Qt::white);
        latest.fill(Qt::white);
        QrFixtures::draw(first, QPoint(20, 20), QrFixtures::web);
        QrFixtures::draw(latest, QPoint(20, 20), QrFixtures::chinese);

        QrCodeService scanner;
        QSignalSpy started(&scanner, &QrCodeService::scanStarted);
        QList<QString> delivered;
        connect(&scanner, &QrCodeService::resultsReady, this, [&delivered](const QList<QrCodeResult>& results) {
            delivered.append(results.isEmpty() ? QString{} : results.front().text);
        });
        scanner.scan(first);
        QCOMPARE(started.count(), 1);
        scanner.scan(first, {}, 50);
        scanner.scan(latest, {}, 50);
        QCOMPARE(started.count(), 1);
        QTRY_COMPARE(delivered, QList<QString>{QrFixtures::chineseText});
        QCOMPARE(started.count(), 2);
    }
    void documentMergeFitsPhysicalPixelsInsideThePage()
    {
        QImage source(96, 48, QImage::Format_ARGB32);
        source.fill(Qt::transparent);
        QPainter(&source).fillRect(QRect(0, 0, 48, 48), Qt::red);
        source.setDevicePixelRatio(2);
        const DocumentMerge::Options options{{120, 100}, 10, Qt::blue, 90};
        const auto fixed = DocumentMerge::renderPage(source, source.size(), options);
        QCOMPARE(fixed.size(), QSize(120, 100));
        QCOMPARE(fixed.pixelColor(27, 50), QColor(Qt::red));
        QCOMPARE(fixed.pixelColor(5, 50), QColor(Qt::blue));
        QCOMPARE(fixed.pixelColor(96, 50), QColor(Qt::blue));
        QCOMPARE(DocumentMerge::renderPage(source, source.size(), options, {60, 60}).size(), QSize(60, 50));
        QCOMPARE(DocumentMerge::renderPage(source, source.size(), {}).size(), source.size());
        QCOMPARE(DocumentMerge::pageSize(source.size(), {.pageSize = QSize(120, 0)}), QSize(120, 48));
    }
    void exportsMergedImagesInPageOrderAndKeepsExistingFilesOnFailure()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QImage red(180, 120, QImage::Format_RGB32);
        QImage blue(120, 180, QImage::Format_RGB32);
        red.fill(Qt::red);
        blue.fill(Qt::blue);
        const auto redPath = folder.filePath(QStringLiteral("横向 图.png"));
        const auto bluePath = folder.filePath(QStringLiteral("纵向 图.png"));
        QVERIFY(ImageIO::writePng(redPath, red));
        QVERIFY(ImageIO::writePng(bluePath, blue));
        DocumentMerge document;
        document.append(ImageIO::readFiles({redPath, folder.filePath("wrong.png"), bluePath, redPath}, {32, 32}));
        QCOMPARE(document.pages().size(), 3);
        QCOMPARE(document.pages().first().sourceSize, red.size());
        QCOMPARE(document.pages().first().image.width(), 32);
        document.remove({2});
        document.move(1, 0);
        QCOMPARE(document.pages().first().path, bluePath);
        const auto pdfPath = folder.filePath(QStringLiteral("合并 文档.pdf"));
        const auto pptxPath = folder.filePath(QStringLiteral("合并 演示.pptx"));
        QCOMPARE(ExportService::saveDocument(pdfPath, DocumentExporter::Format::Pdf, document, {}), QString{});
        QCOMPARE(ExportService::saveDocument(pptxPath, DocumentExporter::Format::Pptx, document, {}), QString{});

        const auto verifyColors = [&](const QList<QImage>& pages) {
            QCOMPARE(pages.size(), 2);
            QCOMPARE(pages.at(0).size(), blue.size());
            QCOMPARE(pages.at(1).size(), red.size());
            const auto first = pages.at(0).pixelColor(50, 50);
            const auto next = pages.at(1).pixelColor(50, 50);
            QVERIFY(first.blue() > 245 && first.red() < 10);
            QVERIFY(next.red() > 245 && next.blue() < 10);
        };
        QFile pdf(pdfPath);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        const auto originalPdf = pdf.readAll();
        pdf.close();
        QVERIFY(originalPdf.startsWith("%PDF-1.4"));
        QVERIFY(originalPdf.contains("/Count 2"));
        const auto portrait = originalPdf.indexOf("/MediaBox [0 0 90.00 135.00]");
        const auto landscape = originalPdf.indexOf("/MediaBox [0 0 135.00 90.00]");
        QVERIFY(portrait >= 0 && landscape > portrait);
        QList<QImage> pdfImages;
        for (qsizetype at = 0; (at = originalPdf.indexOf("/DCTDecode", at)) >= 0;) {
            const auto start = originalPdf.indexOf("\nstream\n", at) + 8;
            at = originalPdf.indexOf("\nendstream", start);
            QVERIFY(at > start);
            pdfImages.append(QImage::fromData(originalPdf.sliced(start, at - start), "JPEG"));
        }
        verifyColors(pdfImages);
        const auto xrefAt = originalPdf.lastIndexOf("startxref\n") + 10;
        const auto offset = originalPdf.sliced(xrefAt, originalPdf.indexOf('\n', xrefAt) - xrefAt).toInt();
        QVERIFY(originalPdf.sliced(offset).startsWith("xref\n"));

        QFile archive(pptxPath);
        QVERIFY(archive.open(QIODevice::ReadOnly));
        QDataStream zip(&archive);
        zip.setByteOrder(QDataStream::LittleEndian);
        QHash<QByteArray, QByteArray> entries;
        quint32 signature = 0;
        zip >> signature;
        while (signature == 0x04034b50) {
            QVERIFY(archive.seek(archive.pos() + 14));
            quint32 length, originalLength;
            quint16 nameLength, extraLength;
            zip >> length >> originalLength >> nameLength >> extraLength;
            QCOMPARE(originalLength, length);
            const auto name = archive.read(nameLength);
            QVERIFY(archive.seek(archive.pos() + extraLength));
            entries.insert(name, archive.read(length));
            zip >> signature;
        }
        QCOMPARE(signature, quint32(0x02014b50));
        const auto centralStart = archive.pos() - 4;
        const auto endOffset = archive.size() - 22;
        QVERIFY(archive.seek(endOffset));
        quint16 disk, centralDisk, onDisk, total, commentSize;
        quint32 centralSize, startOffset;
        zip >> signature >> disk >> centralDisk >> onDisk >> total >> centralSize >> startOffset >> commentSize;
        QCOMPARE(zip.status(), QDataStream::Ok);
        QCOMPARE(signature, quint32(0x06054b50));
        QCOMPARE(total, entries.size());
        QCOMPARE(startOffset, centralStart);
        QCOMPARE(startOffset + centralSize, endOffset);
        QVERIFY(entries.value("ppt/presentation.xml").contains("cx=\"1143000\" cy=\"1714500\""));
        QVERIFY(entries.value("ppt/slides/slide2.xml").contains("y=\"476250\""));
        QVERIFY(entries.value("ppt/slides/_rels/slide2.xml.rels").contains("../media/image2.jpeg"));
        verifyColors({QImage::fromData(entries.value("ppt/media/image1.jpeg")), QImage::fromData(entries.value("ppt/media/image2.jpeg"))});
        QVERIFY(QFile::remove(redPath));
        QVERIFY(ExportService::saveDocument(pdfPath, DocumentExporter::Format::Pdf, document, {}).contains(QStringLiteral("第 2 页")));
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.readAll(), originalPdf);
    }
    void imageEditDocumentBakesAnnotationsAndUndoesInOrder()
    {
        QImage original(24, 16, QImage::Format_RGB32);
        original.fill(Qt::white);
        original.setPixelColor(20, 10, Qt::blue);
        original.setDevicePixelRatio(2);
        ImageEditDocument document(original);
        auto& annotations = document.annotations();
        annotations.style().color = Qt::red;
        annotations.size(AnnotationTool::Pen) = 2;
        annotations.begin(AnnotationTool::Pen, QPointF(5, 3));
        annotations.end(QPointF(8, 3), document.image());
        const auto baked = document.renderedImage();
        QCOMPARE(baked.pixelColor(12, 6), QColor(Qt::red));

        QVERIFY(document.crop(QRect(2, 1, 9, 6), QRect(0, 0, 12, 8)));
        const auto cropped = baked.copy(4, 2, 18, 12);
        QCOMPARE(document.image(), cropped);
        QCOMPARE(document.image().devicePixelRatio(), 2.0);
        QVERIFY(document.rotateClockwise());
        QCOMPARE(document.image().size(), QSize(12, 18));
        QCOMPARE(document.image().pixelColor(3, 16), QColor(Qt::blue));
        QVERIFY(document.flipHorizontally());
        QCOMPARE(document.image().pixelColor(8, 16), QColor(Qt::blue));
        QCOMPARE(document.image().devicePixelRatio(), 2.0);

        const auto transformed = document.image();
        annotations.begin(AnnotationTool::Pen, QPointF(1, 1));
        QVERIFY(!document.undo());
        QVERIFY(!document.rotateClockwise());
        annotations.end(QPointF(4, 1), document.image());
        QVERIFY(document.renderedImage() != transformed);
        QVERIFY(document.undo());
        QCOMPARE(document.renderedImage(), transformed);
        QVERIFY(document.undo());
        QCOMPARE(document.image().pixelColor(3, 16), QColor(Qt::blue));
        QVERIFY(document.undo());
        QCOMPARE(document.image(), cropped);
        QVERIFY(document.undo());
        QCOMPARE(document.image(), baked);
        QVERIFY(document.undo());
        QCOMPARE(document.image(), original);
        QVERIFY(!document.canUndo());
    }
    void imageEditDocumentLimitsHistoryAndResetsForNewImage()
    {
        QImage image(20, 16, QImage::Format_RGB32);
        image.fill(Qt::white);
        ImageEditDocument document(image);
        for (int step = 0; step < 13; ++step) QVERIFY(document.rotateClockwise());
        for (int step = 0; step < 12; ++step) QVERIFY(document.undo());
        QCOMPARE(document.image().size(), QSize(16, 20));
        QVERIFY(!document.undo());

        QVERIFY(document.rotateClockwise());
        document.annotations().begin(AnnotationTool::Pen, QPointF(4, 4));
        document.annotations().end(QPointF(8, 4), document.image());
        document.setImage(image);
        QVERIFY(!document.canUndo());
        QCOMPARE(document.renderedImage(), image);
    }
    void readsExifOrientationAndWritesPngAtomically()
    {
        QImage input(12, 8, QImage::Format_ARGB32);
        input.fill(Qt::red);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(input.save(&buffer, "JPEG"));
        // APP1 Exif segment with orientation 6 (90 degrees clockwise).
        jpeg.insert(2, QByteArray::fromHex("ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        const auto jpegPath = temp_.filePath("orientation.jpg");
        QFile jpegFile(jpegPath);
        QVERIFY(jpegFile.open(QIODevice::WriteOnly));
        QCOMPARE(jpegFile.write(jpeg), jpeg.size());
        jpegFile.close();
        QCOMPARE(ImageIO::read(jpegPath).size(), QSize(8, 12));
        QCOMPARE(ImageIO::read(jpegPath, QSize(8, 6)).size(), QSize(4, 6));

        const auto pngPath = temp_.filePath("atomic.png");
        QVERIFY(ImageIO::writePng(pngPath, input));
        QVERIFY(!ImageIO::writePng(pngPath, {}));
        QCOMPARE(ImageIO::read(pngPath).pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(ImageIO::read(pngPath, QSize(6, 6)).size(), QSize(6, 4));
        QCOMPARE(ImageIO::read(pngPath, QSize(100, 100)).size(), input.size());
    }
    void mapsSelectionToImagePixels_data()
    {
        QTest::addColumn<QRectF>("selection");
        QTest::addColumn<QRectF>("bounds");
        QTest::addColumn<QSize>("imageSize");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("fractional overlay") << QRectF(1, 2, 3, 5.25) << QRectF(0, 0, 100, 80)
            << QSize(150, 160) << QRect(1, 4, 5, 11);
        QTest::newRow("negative display origin") << QRectF(-1919, 34, 3, 5.25) << QRectF(-1920, 32, 1280, 800)
            << QSize(1920, 1600) << QRect(1, 4, 5, 11);
        QTest::newRow("negative fractional display origin") << QRectF(-1919.2, 0, 8, 10) << QRectF(-1920, 0, 1920, 1080)
            << QSize(2400, 1350) << QRect(1, 0, 10, 13);
        QTest::newRow("clipped preview") << QRectF(-2, 8, 6, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect(0, 32, 10, 8);
        QTest::newRow("full image") << QRectF(0, 0, 7, 11) << QRectF(0, 0, 7, 11)
            << QSize(29, 31) << QRect(0, 0, 29, 31);
        QTest::newRow("outside preview") << QRectF(8, 2, 4, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect();
        QTest::newRow("empty selection") << QRectF(3.5, 4, 0, 4) << QRectF(0, 0, 8, 10)
            << QSize(20, 40) << QRect();
        QTest::newRow("floating pixel boundary") << QRectF(100, 20, 20, 40) << QRectF(0, 0, 300, 900)
            << QSize(1305, 3915) << QRect(435, 87, 87, 174);
        QTest::newRow("genuine fractional edges") << QRectF(99.999, 20, 20.002, 40) << QRectF(0, 0, 300, 900)
            << QSize(1305, 3915) << QRect(434, 87, 89, 174);
    }
    void mapsSelectionToImagePixels()
    {
        QFETCH(QRectF, selection);
        QFETCH(QRectF, bounds);
        QFETCH(QSize, imageSize);
        QFETCH(QRect, expected);
        QCOMPARE(CoordinateMapper::toImagePixels(selection, bounds, imageSize), expected);
    }
    void mapsIntegerPreviewBoundariesExactly()
    {
        const QRect preview(0, 0, 300, 900);
        const QSize image(1305, 3915);
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(100, 20, 20, 40), preview, image), QRect(435, 87, 87, 174));
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(99, 19, 21, 41), preview, image), QRect(430, 82, 92, 179));
        QCOMPARE(CoordinateMapper::toImagePixels(QRect(-1, 899, 2, 3), preview, image), QRect(0, 3910, 5, 5));
    }
    void mapsPointerToOnePhysicalPixel()
    {
        const QRectF retina(0, 0, 300, 900);
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(20.5, 87.75), retina, QSize(600, 1800)), QPoint(41, 175));
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-6, 905), retina, QSize(600, 1800)), QPoint(0, 1799));
        const QRectF offset(-1920, 0, 1920, 1080);
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-1919.2, 5.2), offset, QSize(2400, 1350)), QPoint(1, 6));
        QCOMPARE(CoordinateMapper::toImagePixel(QPointF(-1919.201, 5.2), offset, QSize(2400, 1350)), QPoint(0, 6));
    }
    void centersCropsToFillThePinViewport()
    {
        const QSize image(240, 160);
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(50, 50)), QRect(40, 0, 160, 160));
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(50, 50), 2), QRect(80, 40, 80, 80));
        QCOMPARE(CoordinateMapper::centeredCrop(image, QSize(120, 80)), QRect(0, 0, 240, 160));
        QCOMPARE(CoordinateMapper::centeredCrop(QSize(1, 3), QSize(50, 50), 10), QRect(0, 1, 1, 1));
    }
    void exportServiceAppliesSideEffectsOnlyAfterSuccess()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        input.setDevicePixelRatio(2);
        const QRectF region(3, 4, 50, 40);
        const ExportContext capture{12, QGuiApplication::primaryScreen(), region};
        CapturePreferences preferences;
        preferences.copyAutomatically = true;
        const auto path = temp_.filePath("rounded.png");

        QVERIFY(!ExportService::savePng(temp_.filePath("missing/rounded.png"), input, preferences, capture));
        QVERIFY(savedCaptures().isEmpty());
        QVERIFY(CapturePreferences::lastSelection().isEmpty());
        QCOMPARE(QGuiApplication::clipboard()->text(), TestSupport::kClipboardBeforeExport);
        QVERIFY(ExportService::copyImage(input, capture));
        QVERIFY(savedCaptures().isEmpty());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
        const auto copied = QGuiApplication::clipboard()->image();
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(50, 40), QColor(Qt::white));
        QCOMPARE(input.pixelColor(0, 0), QColor(Qt::white));

        QSettings().clear();
        QVERIFY(ExportService::savePng(path, input, preferences, capture));
        const auto png = ImageIO::read(path);
        QCOMPARE(png.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(QGuiApplication::clipboard()->image().pixelColor(0, 0), png.pixelColor(0, 0));
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(savedCaptures().first().path, path);
        QCOMPARE(savedCaptures().first().size, input.size());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);

        preferences.recordHistory = false;
        const auto workspacePath = temp_.filePath("workspace.png");
        QVERIFY(ExportService::savePng(workspacePath, input, preferences, {.cornerRadius = 12}));
        QCOMPARE(ImageIO::read(workspacePath).pixelColor(0, 0).alpha(), 0);
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);
    }
    void exportServiceSharesTheRetinaShadowBetweenCopyAndSave()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        input.setDevicePixelRatio(2);
        const QRectF region(3, 4, 50, 40);
        const ExportContext context{6, QGuiApplication::primaryScreen(), region, QColor(190, 20, 35, 64)};
        QVERIFY(ExportService::copyImage(input, context));
        const auto copied = QGuiApplication::clipboard()->image();
        QCOMPARE(copied.size(), QSize(180, 160));
        QCOMPARE(copied.devicePixelRatio(), 2.0);
        QCOMPARE(copied.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(copied.pixelColor(90, 80), QColor(Qt::white));
        const auto shadow = copied.pixelColor(90, 124);
        QVERIFY(shadow.alpha() > 0 && shadow.alpha() < 255);
        QVERIFY(shadow.red() > shadow.green());
        QCOMPARE(CapturePreferences::lastSelection().value("region").toRectF(), region);

        const auto path = temp_.filePath(QStringLiteral("shadow.png"));
        QVERIFY(ExportService::savePng(path, input, CapturePreferences{}, context));
        auto saved = ImageIO::read(path).convertToFormat(copied.format());
        saved.setDevicePixelRatio(copied.devicePixelRatio());
        QCOMPARE(saved, copied);
        QCOMPARE(savedCaptures().first().size, copied.size());
    }
    void recordPinnedCaptureArchivesWithoutChangingClipboard()
    {
        QImage input(100, 80, QImage::Format_RGB32);
        input.fill(Qt::white);
        input.setDevicePixelRatio(2);
        const QRectF region(5, 6, 50, 40);
        const ExportContext context{12, QGuiApplication::primaryScreen(), region};

        CapturePreferences preferences;
        preferences.copyAutomatically = true;
        preferences.recordHistory = true;
        preferences.output(CaptureOutputKind::Screenshot).directory = temp_.path();

        QGuiApplication::clipboard()->setText(TestSupport::kClipboardBeforeExport);
        auto archive = ExportService::recordPinnedCapture(input, preferences, context);
        QCOMPARE(CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF(), region);
        QVERIFY(archive.result());
        QCOMPARE(QGuiApplication::clipboard()->text(), TestSupport::kClipboardBeforeExport);
        QCOMPARE(CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF(), region);
        const auto entries = savedCaptures();
        QCOMPARE(entries.size(), 1);
        QVERIFY(entries.first().path.startsWith(temp_.path()));
        const auto archived = ImageIO::read(entries.first().path);
        QCOMPARE(archived.size(), input.size());
        QCOMPARE(archived.pixelColor(0, 0).alpha(), 0);

        preferences.recordHistory = false;
        const QRectF secondRegion(10, 12, 40, 30);
        QVERIFY(!ExportService::recordPinnedCapture(input, preferences, {0, QGuiApplication::primaryScreen(), secondRegion}).isValid());
        QCOMPARE(savedCaptures().size(), 1);
        QCOMPARE(CapturePreferences::lastSelection().value(QStringLiteral("region")).toRectF(), secondRegion);
    }
    void concurrentPinsKeepDistinctArchives()
    {
        QTemporaryDir directory;
        CapturePreferences prefs;
        prefs.output(CaptureOutputKind::Screenshot) = {directory.path(), QStringLiteral("pin")};
        QImage image(64, 64, QImage::Format_RGB32);
        image.fill(Qt::red);
        auto first = ExportService::recordPinnedCapture(image, prefs, {});
        image.fill(Qt::blue);
        auto second = ExportService::recordPinnedCapture(image, prefs, {});
        QVERIFY(first.result());
        QVERIFY(second.result());
        QCOMPARE(savedCaptures().size(), 2);
        QCOMPARE(ImageIO::read(directory.filePath("pin.png")).pixelColor(0, 0), QColor(Qt::red));
        QCOMPARE(ImageIO::read(directory.filePath("pin-2.png")).pixelColor(0, 0), QColor(Qt::blue));
    }

    void appliesInitialToolDefaultsAndMultiFormatExport()
    {
        CapturePreferences::InitialToolDefaults defaults;
        defaults.rectShape = AnnotationShape::Star;
        defaults.arrowForm = ArrowForm::Double;
        defaults.penForm = PenForm::Soft;
        defaults.numberForm = NumberForm::Letters;
        defaults.lineWidth = 9;
        defaults.textSize = 36;
        defaults.numberSize = 40;
        defaults.mosaicSize = 22;

        AnnotationDocument doc;
        doc.style().color = QColor("#1684fc");
        doc.style().filled = true;
        doc.style().dashed = true;
        doc.style().bold = true;
        doc.style().italic = true;
        doc.style().blurred = true;
        doc.size(AnnotationTool::Eraser) = 24;
        defaults.applyTo(doc);
        QCOMPARE(doc.style().color, defaultAnnotationColor);
        QVERIFY(!doc.style().filled);
        QVERIFY(!doc.style().dashed);
        QVERIFY(!doc.style().bold);
        QVERIFY(!doc.style().italic);
        QVERIFY(!doc.style().blurred);
        QCOMPARE(doc.size(AnnotationTool::Eraser), 10);
        QCOMPARE(doc.style().shape, AnnotationShape::Star);
        QCOMPARE(doc.style().arrowForm, ArrowForm::Double);
        QVERIFY(doc.style().doubleArrow);
        QCOMPARE(doc.style().penForm, PenForm::Soft);
        QCOMPARE(doc.style().numberForm, NumberForm::Letters);
        QVERIFY(doc.style().letters);
        QCOMPARE(doc.size(AnnotationTool::Rectangle), 9);
        QCOMPARE(doc.size(AnnotationTool::Text), 36);
        QCOMPARE(doc.size(AnnotationTool::Number), 40);
        QCOMPARE(doc.style().mosaicBlockSize, 22);

        QCOMPARE(ImageIO::formatForPath(QStringLiteral("/tmp/a.jpg")), QByteArrayLiteral("JPEG"));
        QCOMPARE(ImageIO::formatForPath(QStringLiteral("/tmp/a.PNG")), QByteArrayLiteral("PNG"));
        QVERIFY(ImageIO::saveFilter().contains(QStringLiteral("*.jpg")));

        QImage transparent(32, 24, QImage::Format_ARGB32_Premultiplied);
        transparent.fill(Qt::transparent);
        {
            QPainter p(&transparent);
            p.fillRect(8, 6, 16, 12, QColor("#ff3d41"));
        }
        const QString jpgPath = temp_.filePath(QStringLiteral("out.jpg"));
        CapturePreferences prefs;
        prefs.recordHistory = false;
        QVERIFY(ExportService::saveImage(jpgPath, transparent, prefs, {}));
        const QImage decodedJpg = ImageIO::read(jpgPath);
        QCOMPARE(decodedJpg.size(), QSize(32, 24));
        // Transparent corners must be composited onto white, not black.
        QVERIFY(decodedJpg.pixelColor(0, 0).lightness() > 240);
    }
    void matchesSaveFilterSuffixAndEncoder()
    {
        const auto filters = ImageIO::saveFilter().split(QStringLiteral(";;"));
        const auto jpeg = filters.at(1);
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/dir.v1/image"), jpeg), QStringLiteral("/tmp/dir.v1/image.jpg"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.bmp"), jpeg), QStringLiteral("/tmp/image.jpg"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.JPEG"), jpeg), QStringLiteral("/tmp/image.JPEG"));
        QCOMPARE(ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.jpg"), filters.front()), QStringLiteral("/tmp/image.png"));
        if (ImageIO::supportsWebp()) {
            const auto webp = ImageIO::pathForSaveFilter(QStringLiteral("/tmp/image.png"), filters.last());
            QCOMPARE(webp, QStringLiteral("/tmp/image.webp"));
            QCOMPARE(ImageIO::formatForPath(webp), QByteArrayLiteral("WEBP"));
        }

        const QString unsupported = temp_.filePath(QStringLiteral("unsupported.bmp"));
        QImage image(16, 16, QImage::Format_RGB32);
        image.fill(Qt::white);
        QVERIFY(!ExportService::saveImage(unsupported, image, CapturePreferences{}, {}));
        QVERIFY(!QFileInfo::exists(unsupported));
    }
    void cachesSelectionShadowAcrossSizesAndDprConsistently()
    {
        const QColor color(24, 96, 180, 96);
        for (const int dpr : {1, 2}) {
            for (const int radius : {0, 10}) {
                const QSize logical(140, 90);
                QImage first(logical * dpr, QImage::Format_ARGB32_Premultiplied);
                first.setDevicePixelRatio(dpr);
                first.fill(Qt::transparent);
                {
                    QPainter p(&first);
                    ExportService::paintSelectionShadow(p, QRectF(24, 24, 92, 42), radius, color);
                }
                // Second call with the same radius/color/dpr hits the 9-slice cache.
                QImage second(logical * dpr, QImage::Format_ARGB32_Premultiplied);
                second.setDevicePixelRatio(dpr);
                second.fill(Qt::transparent);
                {
                    QPainter p(&second);
                    ExportService::paintSelectionShadow(p, QRectF(24, 24, 92, 42), radius, color);
                }
                QCOMPARE(second, first);
                // Interior of the selection must stay completely transparent while the outer margin has shadow.
                QCOMPARE(first.pixelColor(70 * dpr, 45 * dpr).alpha(), 0);
                QVERIFY(first.pixelColor(70 * dpr, (24 + 42 + 4) * dpr).alpha() > 0);
                // Verify horizontal symmetry along the straight bottom edge.
                QCOMPARE(first.pixelColor(50 * dpr, (24 + 42 + 4) * dpr),
                         first.pixelColor(90 * dpr, (24 + 42 + 4) * dpr));
            }
        }
    }
    void enforcesUndoMemoryBudgetWhileKeepingLatestStep()
    {
        QImage base(100, 100, QImage::Format_RGB32);
        base.fill(Qt::white);
        base.setPixelColor(0, 0, Qt::red);
        const qint64 oneFrameBytes = base.sizeInBytes();
        QVERIFY(oneFrameBytes > 0);

        ImageEditDocument doc(base);
        doc.setHistoryMemoryBudget(oneFrameBytes * 2 + 128);
        for (int i = 0; i < 4; ++i) QVERIFY(doc.rotateClockwise());
        QCOMPARE(doc.historyCount(), 2);
        QCOMPARE(doc.historyBytes(), oneFrameBytes * 2);

        QVERIFY(doc.undo());
        QCOMPARE(doc.historyCount(), 1);
        QCOMPARE(doc.historyBytes(), oneFrameBytes);
        QVERIFY(doc.undo());
        QCOMPARE(doc.historyCount(), 0);
        QCOMPARE(doc.historyBytes(), 0);
        QVERIFY(!doc.undo());

        // Even when a single frame exceeds the budget, the most recent step is always kept.
        doc.setHistoryMemoryBudget(oneFrameBytes / 4);
        QVERIFY(doc.rotateClockwise());
        QVERIFY(doc.rotateClockwise());
        QCOMPARE(doc.historyCount(), 1);
        QCOMPARE(doc.historyBytes(), oneFrameBytes);
        QVERIFY(doc.undo());
        QCOMPARE(doc.historyCount(), 0);
        QCOMPARE(doc.historyBytes(), 0);
    }
    void enforcesCollageUndoMemoryBudgetAndRenderPixelCap()
    {
        auto makeImage = [](int w, int h, QColor c) {
            QImage img(w, h, QImage::Format_RGB32);
            img.fill(c);
            return img;
        };
        const QImage first = makeImage(120, 100, Qt::red);
        const qint64 oneImageBytes = first.sizeInBytes();
        CollageDocument collage;
        collage.setHistoryMemoryBudget(oneImageBytes * 2 + 128);
        const quint64 id = collage.add({{QStringLiteral("a.png"), first}});
        QVERIFY(collage.replace(id, {QStringLiteral("b.png"), makeImage(120, 100, Qt::green)}));
        QVERIFY(collage.replace(id, {QStringLiteral("c.png"), makeImage(120, 100, Qt::blue)}));
        QVERIFY(collage.replace(id, {QStringLiteral("d.png"), makeImage(120, 100, Qt::yellow)}));
        QVERIFY(collage.historyCount() >= 1);
        QVERIFY(collage.historyBytes() <= oneImageBytes * 2 + 128);

        // Extreme canvas size must be scaled down safely instead of exhausting memory.
        auto props = collage.properties();
        props.size = QSize(20000, 10000);
        collage.setProperties(props);
        const QImage rendered = collage.render();
        QVERIFY(!rendered.isNull());
        QVERIFY(qint64(rendered.width()) * rendered.height() <= CollageDocument::kMaxRenderPixels);
    }

    void bakesAnnotationsAndWatermarkDuringTransformsEvenWhenAnnotationUndoIsEmpty()
    {
        QImage base(240, 180, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) {
                base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
            }
        }
        const auto evictAnnotationUndo = [&](ImageEditDocument& doc, qsizetype blurIdx) {
            doc.annotations().beginEdit(blurIdx);
            doc.annotations().moveEdit(QPointF(4, 0), doc.image());
            doc.annotations().finishEdit();
            QVERIFY(doc.annotations().undo());
            QVERIFY(!doc.annotations().canUndo());
            QVERIFY(doc.annotations().hasRenderableAnnotations());
        };

        // 1. Rotate, flip, and crop preserve rectangle, mosaic, Gaussian blur, and watermark when annotation undo_ is empty.
        {
            ImageEditDocument doc(base);
            doc.annotations().setImageHistoryMemoryBudget(1024);
            doc.annotations().style().color = Qt::red;
            doc.annotations().style().filled = true;
            doc.annotations().begin(AnnotationTool::Rectangle, QPointF(10, 10), false);
            doc.annotations().end(QPointF(40, 40), base);
            QVERIFY(doc.annotations().setWatermark(QStringLiteral("WM"), QColor(0, 0, 255), 24, 0, 60));
            doc.annotations().style().blurred = true;
            doc.annotations().style().mosaicBlockSize = 12;
            doc.annotations().begin(AnnotationTool::Mosaic, QPointF(60, 40), false);
            doc.annotations().end(QPointF(200, 150), base);
            evictAnnotationUndo(doc, doc.annotations().annotations().size() - 1);

            const QImage expectedBaked = doc.renderedImage();
            QCOMPARE(expectedBaked.pixelColor(25, 25), QColor(Qt::red));
            QVERIFY(expectedBaked.pixelColor(130, 95).red() > 40 && expectedBaked.pixelColor(130, 95).red() < 215);

            QVERIFY(doc.rotateClockwise());
            QCOMPARE(doc.image(), expectedBaked.transformed(QTransform().rotate(90)));
        }

        // 2. Flip and crop also bake active annotations when undo_ is empty.
        {
            ImageEditDocument doc(base);
            doc.annotations().setImageHistoryMemoryBudget(64);
            doc.annotations().style().blurred = false;
            doc.annotations().style().mosaicBlockSize = 12;
            doc.annotations().begin(AnnotationTool::Mosaic, QPointF(40, 30), false);
            doc.annotations().end(QPointF(180, 140), base);
            evictAnnotationUndo(doc, 0);
            const QImage expectedBaked = doc.renderedImage();
            QVERIFY(doc.flipHorizontally());
            QCOMPARE(doc.image(), expectedBaked.transformed(QTransform().scale(-1, 1)));
        }
        {
            ImageEditDocument doc(base);
            doc.annotations().setImageHistoryMemoryBudget(1024);
            doc.annotations().style().blurred = true;
            doc.annotations().style().mosaicBlockSize = 12;
            doc.annotations().begin(AnnotationTool::Mosaic, QPointF(20, 20), false);
            doc.annotations().end(QPointF(180, 140), base);
            evictAnnotationUndo(doc, 0);
            const QImage expectedBaked = doc.renderedImage();
            QVERIFY(doc.crop(QRect(20, 20, 160, 120), base.rect()));
            QCOMPARE(doc.image(), expectedBaked.copy(QRect(20, 20, 160, 120)));
        }

        // 3. Watermark-only with empty annotation undo_ is still baked during rotation.
        {
            ImageEditDocument doc(base);
            doc.annotations().setImageHistoryMemoryBudget(1024);
            QVERIFY(doc.annotations().setWatermark(QStringLiteral("ONLY"), QColor(255, 0, 0), 28, 0, 80));
            doc.annotations().style().blurred = true;
            doc.annotations().begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
            doc.annotations().end(QPointF(180, 140), base);
            QVERIFY(doc.annotations().undo());
            QVERIFY(!doc.annotations().canUndo());
            QVERIFY(!doc.annotations().hasVisibleAnnotations());
            QVERIFY(doc.annotations().hasRenderableAnnotations());
            const QImage expectedBaked = doc.renderedImage();
            QVERIFY(expectedBaked != base);
            QVERIFY(doc.rotateClockwise());
            QCOMPARE(doc.image(), expectedBaked.transformed(QTransform().rotate(90)));
        }

        // 4. All annotations erased -> transform operates cleanly on unannotated base image.
        {
            ImageEditDocument doc(base);
            doc.annotations().style().blurred = true;
            doc.annotations().begin(AnnotationTool::Mosaic, QPointF(20, 20), false);
            doc.annotations().end(QPointF(120, 120), base);
            doc.annotations().remove(0);
            QVERIFY(!doc.annotations().hasRenderableAnnotations());
            QVERIFY(doc.rotateClockwise());
            QCOMPARE(doc.image(), base.transformed(QTransform().rotate(90)));
        }
    }
};

} // namespace

QTEST_MAIN(CoreImagingTests)
#include "imaging_tests.moc"
