#include "annotation/annotation_document.h"
#include "capture/capture_selection.h"
#include "support/core_test_base.h"

#include <QPainter>
#include <QTest>

namespace {

using namespace TestSupport;

class CoreAnnotationTests final : public CoreTestBase
{
    Q_OBJECT

private slots:
    void initTestCase() { initCoreTestCase(QStringLiteral("ZiSnapCoreAnnotationTests")); }
    void init() { resetCoreTestState(); }


    void annotationDocumentRendersToolsAtNativeResolution()
    {
        QImage base(320, 240, QImage::Format_RGB32);
        base.fill(Qt::white);
        base.setDevicePixelRatio(2);
        const QRectF bounds(QPointF(), base.deviceIndependentSize());
        AnnotationDocument document;
        document.setGeometry(bounds, bounds);
        document.style().color = Qt::red;
        const auto draw = [&](AnnotationTool tool, QPointF start, QPointF end) {
            document.begin(tool, start);
            document.move(end);
            document.end(end, base);
        };

        document.style().filled = true;
        draw(AnnotationTool::Rectangle, {10, 10}, {30, 30});
        draw(AnnotationTool::Arrow, {45, 20}, {85, 20});
        draw(AnnotationTool::Pen, {95, 20}, {135, 20});
        document.begin(AnnotationTool::Text, {12, 64});
        const auto beforeText = document.render(base);
        document.finishText(QStringLiteral("Test"));
        const auto afterText = document.render(base);
        QVERIFY(afterText != beforeText);
        draw(AnnotationTool::Number, {105, 78}, {105, 78});
        draw(AnnotationTool::Number, {135, 78}, {135, 78});
        QCOMPARE(document.annotations()[4].number, 1);
        QCOMPARE(document.annotations()[5].number, 2);
        QVERIFY(document.undo());
        draw(AnnotationTool::Number, {135, 78}, {135, 78});
        QCOMPARE(document.annotations().last().number, 2);
        document.style().letters = true;
        draw(AnnotationTool::Number, {72, 78}, {72, 78});
        QCOMPARE(document.annotations().last().number, 1);

        const auto rendered = document.render(base);
        QCOMPARE(rendered.size(), base.size());
        QCOMPARE(rendered.devicePixelRatio(), 2.0);
        QCOMPARE(rendered.pixelColor(40, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(108, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(220, 40), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(188, 156), QColor(Qt::red));
        QCOMPARE(base.pixelColor(40, 40), QColor(Qt::white));

        document.clear();
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        document.size(AnnotationTool::Mosaic) = 10;
        draw(AnnotationTool::Mosaic, {20, 20}, {60, 60});
        const auto mosaic = document.render(base);
        QCOMPARE(mosaic.pixelColor(61, 61), mosaic.pixelColor(62, 61));
        QVERIFY(mosaic.pixelColor(61, 61) != base.pixelColor(61, 61));
        QCOMPARE(mosaic.pixelColor(5, 5), base.pixelColor(5, 5));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), base);
    }
    void paintsMosaicAlongTheBrushPath()
    {
        QImage base(160, 120, QImage::Format_RGB32);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.size(AnnotationTool::Mosaic) = mosaicBrushWidths.front();
        document.begin(AnnotationTool::Mosaic, {24, 24});
        document.move({104, 24});
        document.end({104, 88}, base);
        QVERIFY(!document.annotations().front().hasBoxHandles());
        const auto stroke = document.render(base);
        QVERIFY(stroke.pixelColor(50, 24) != base.pixelColor(50, 24));
        QVERIFY(stroke.pixelColor(104, 60) != base.pixelColor(104, 60));
        QCOMPARE(stroke.pixelColor(50, 60), base.pixelColor(50, 60));
        QCOMPARE(stroke.pixelColor(50, 31), base.pixelColor(50, 31));

        document.size(AnnotationTool::Mosaic) = mosaicBrushWidths.back();
        document.begin(AnnotationTool::Mosaic, {52, 72});
        document.end({52, 72}, base);
        const auto dab = document.render(base);
        QVERIFY(dab.pixelColor(64, 72) != base.pixelColor(64, 72));
        QCOMPARE(dab.pixelColor(72, 72), base.pixelColor(72, 72));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), stroke);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), dab);
    }
    void annotationDocumentUndoesAnEntireEraseGesture()
    {
        QImage base(170, 100, QImage::Format_RGB32);
        base.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.size(AnnotationTool::Pen) = 6;
        for (int y : {30, 60}) {
            document.begin(AnnotationTool::Pen, {20, qreal(y)});
            document.end({130, qreal(y)}, base);
        }
        const auto both = document.render(base);
        document.size(AnnotationTool::Eraser) = 4;
        document.begin(AnnotationTool::Eraser, {75, 40});
        document.end({75, 50}, base);
        QCOMPARE(document.render(base), both);
        document.size(AnnotationTool::Eraser) = 24;
        document.begin(AnnotationTool::Eraser, {75, 40});
        document.end({75, 50}, base);
        QCOMPARE(document.render(base), base);
        QCOMPARE(document.size(AnnotationTool::Rectangle), 6);
        QCOMPARE(document.size(AnnotationTool::Eraser), 24);
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), both);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), base);
        QVERIFY(document.undo());
        QVERIFY(document.undo());
        QCOMPARE(document.annotations().size(), 1);
        QVERIFY(document.undo());
        QVERIFY(!document.canUndo());
        QCOMPARE(document.render(base), base);
    }
    void keepsSelectionAspectWhileClampingEdgesAndCorners()
    {
        const QRectF screen(0, 0, 250, 200);
        const QRectF region(60, 50, 100, 50);
        QCOMPARE(CaptureSelection::adjust(region, screen, {-80, 180}), QRectF(0, 150, 100, 50));
        QCOMPARE(CaptureSelection::edgesAt(region, {58, 47}, 5), Qt::TopEdge | Qt::LeftEdge);
        QCOMPARE(CaptureSelection::adjust(region, screen, {30, 0}, Qt::RightEdge, true), QRectF(60, 42.5, 130, 65));
        QCOMPARE(CaptureSelection::adjust(region, screen, {150, 150}, Qt::RightEdge | Qt::BottomEdge, true),
                 QRectF(60, 50, 190, 95));
        QCOMPARE(CaptureSelection::adjust(region, screen, {100, 100}, Qt::LeftEdge | Qt::TopEdge, true),
                 QRectF(154, 97, 6, 3));
    }
    void choosesWheelAxisOnlyOutsideTheFourSides()
    {
        const QRectF region(60, 50, 100, 50);
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 30}), QPointF(0, 1));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 130}), QPointF(0, -1));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {50, 60}), QPointF(1, 0));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {180, 60}), QPointF(-1, 0));
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {30, 30}), QPointF());
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 50}), QPointF());
        QCOMPARE(CaptureSelection::outsideWheelDirection(region, {120, 60}), QPointF());
    }
    void editsTopmostAnnotationAndReplaysChangesWithoutEditingHandles()
    {
        QImage base(240, 200, QImage::Format_RGB32);
        base.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.style().color = Qt::red;
        document.style().filled = true;
        document.begin(AnnotationTool::Rectangle, {10, 10});
        document.end({55, 45}, base);
        document.style().color = Qt::blue;
        document.begin(AnnotationTool::Rectangle, {25, 25});
        document.end({65, 65}, base);
        const auto original = document.render(base);
        const auto hit = document.hitTest({35, 35});
        QVERIFY(hit);
        QCOMPARE(*hit, qsizetype(1));
        document.beginEdit(*hit);
        document.moveEdit({90, 30}, base);
        document.moveEdit({85, 25}, base);
        document.finishEdit();
        QCOMPARE(document.render(base).pixelColor(35, 35), QColor(Qt::red));
        const auto moved = document.render(base);
        QCOMPARE(moved.pixelColor(120, 60), QColor(Qt::blue));
        document.beginEdit(*hit);
        document.moveEdit({20, 20}, base, Qt::RightEdge | Qt::BottomEdge);
        document.finishEdit();
        QCOMPARE(document.bounds(*hit), QRectF(110, 50, 60, 60));
        document.remove(*hit);
        QCOMPARE(document.render(base).pixelColor(120, 60), QColor(Qt::white));
        QVERIFY(document.undo());
        QCOMPARE(document.bounds(*hit), QRectF(110, 50, 60, 60));
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), moved);
        QVERIFY(document.undo());
        QCOMPARE(document.render(base), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(base), moved);
        document.beginEdit(*hit);
        document.moveEdit({10, 10}, base);
        document.finishEdit(false);
        QCOMPARE(document.render(base), moved);
        QVERIFY(document.canRedo());
        document.beginEdit(*hit);
        document.moveEdit({10, 10}, base);
        document.finishEdit();
        QVERIFY(!document.canRedo());
    }
    void resamplesMosaicFromTheNewRegionWhenMoved()
    {
        QImage base(100, 80, QImage::Format_RGB32);
        base.fill(Qt::red);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 50; x < base.width(); ++x) base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(base.rect(), base.rect());
        document.begin(AnnotationTool::Mosaic, {10, 10});
        document.end({40, 40}, base);
        const auto original = document.annotations().front().mosaic;
        document.beginEdit(0);
        document.moveEdit({50, 0}, base);
        document.finishEdit();
        const auto edited = document.render(base);
        QCOMPARE(edited.pixelColor(70, 15), edited.pixelColor(71, 15));
        QVERIFY(edited.pixelColor(70, 15) != QColor(Qt::red));
        QVERIFY(document.undo());
        QCOMPARE(document.annotations().front().mosaic, original);
    }
    void groupsAndRotatesMultipleMarksInSingleUndoSteps()
    {
        QImage image(420, 360, QImage::Format_RGB32);
        image.setDevicePixelRatio(2);
        image.fill(Qt::white);
        const QRectF region(QPointF{}, image.deviceIndependentSize());
        AnnotationDocument document;
        document.setGeometry(region, region);
        document.style().filled = true;
        document.style().color = Qt::red;
        document.begin(AnnotationTool::Rectangle, {20, 40});
        document.end({50, 60}, image);
        document.style().color = Qt::blue;
        document.begin(AnnotationTool::Pen, {120, 50});
        document.end({150, 50}, image);
        document.style().color = Qt::green;
        document.begin(AnnotationTool::Rectangle, {160, 100});
        document.end({180, 130}, image);
        const auto initial = document.render(image);
        const auto selected = document.hitTest(QRectF(14, 35, 141, 36));
        QCOMPARE(selected, (QList<qsizetype>{0, 1}));
        QVERIFY(document.setGrouped(selected, true));
        QCOMPARE(document.expandGroups({1}), selected);
        QCOMPARE(document.render(image), initial);

        const QPointF pivot(85, 70);
        QTransform turn;
        turn.translate(pivot.x(), pivot.y()).rotate(90).translate(-pivot.x(), -pivot.y());
        document.beginEdit(selected);
        document.transformEdit(QTransform().translate(12, 21), image);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto rotated = document.render(image);
        const auto colorAt = [&](QPointF point) { return rotated.pixelColor((point * 2).toPoint()); };
        QCOMPARE(colorAt({35, 50}), QColor(Qt::white));
        QCOMPARE(colorAt(turn.map(QPointF(35, 50))), QColor(Qt::red));
        QCOMPARE(colorAt(turn.map(QPointF(135, 50))), QColor(Qt::blue));
        QCOMPARE(colorAt({170, 110}), QColor(Qt::green));
        QCOMPARE(rotated.devicePixelRatio(), 2.0);
        const auto hit = document.hitTest(turn.map(QPointF(135, 50)));
        QVERIFY(hit);
        QCOMPARE(document.expandGroups({*hit}), selected);

        QVERIFY(document.undo());
        QCOMPARE(document.render(image), initial);
        QVERIFY(document.isGroup(selected));
        QVERIFY(document.undo());
        QVERIFY(!document.isGroup(selected));
        QVERIFY(document.redo());
        QVERIFY(document.isGroup(selected));
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), rotated);
        QVERIFY(document.setGrouped({1}, false));
        QCOMPARE(document.expandGroups({1}), QList<qsizetype>{1});
        QVERIFY(document.undo());
        QCOMPARE(document.expandGroups({1}), selected);
        document.remove(document.expandGroups({1}));
        QVERIFY(!document.hitTest(turn.map(QPointF(35, 50))));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), rotated);
    }
    void editsAndReplaysOneWatermarkWithinTheSelection()
    {
        QImage image(360, 240, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), QRectF(20, 20, 300, 190));
        QVERIFY(document.setWatermark(QStringLiteral("CONFIDENTIAL"), Qt::black, 22, 45));
        QCOMPARE(document.watermark()->watermarkOpacity, 20);
        const auto original = document.render(image);
        QVERIFY(original != image);
        QCOMPARE(original.pixelColor(10, 100), QColor(Qt::white));
        QVERIFY(!document.hitTest(QPointF(110, 80)));
        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0));
        QCOMPARE(document.annotations().size(), 1);
        const auto edited = document.render(image);
        QVERIFY(edited != original);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), edited);

        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 0));
        QCOMPARE(document.annotations().size(), 1);
        QCOMPARE(document.render(image), image);
        QVERIFY(!document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 0));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), edited);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), image);
        QVERIFY(document.setWatermark(QStringLiteral("Zi-Snap"), Qt::blue, 28, 0, 100));
        const auto opaque = document.render(image);
        QVERIFY(opaque != edited && opaque != image);
        QCOMPARE(opaque.pixelColor(10, 100), QColor(Qt::white));

        QVERIFY(document.setWatermark({}, Qt::blue, 28, 0));
        QCOMPARE(document.render(image), image);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), opaque);
    }
    void attachesConnectorsToShapesAndRestoresTheirLinksInUndo()
    {
        QImage image(240, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Rectangle, {20, 30});
        document.end({60, 70}, image);
        document.style().shape = AnnotationShape::Ellipse;
        document.begin(AnnotationTool::Rectangle, {120, 30});
        document.end({170, 70}, image);
        QVERIFY(!document.linkAnchorAt({40, 50}));
        QCOMPARE(*document.linkAnchorAt({60, 50}), QPointF(60, 50));
        document.begin(AnnotationTool::Line, {60, 50});
        document.end({145, 50}, image);
        const auto line = document.resolvedAnnotation(2);
        QCOMPARE(line.start, QPointF(60, 50));
        QCOMPARE(line.end, QPointF(120, 50));
        QVERIFY(line.startAnchor && line.endAnchor);
        QCOMPARE(*document.linkDeleteHandleAt({90, 50}), qsizetype(2));

        document.beginEdit(1);
        QTransform turn;
        turn.translate(145, 50).rotate(25).translate(-145, -50).translate(20, 50);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto moved = document.resolvedAnnotation(2);
        QVERIFY(moved.start.y() > line.start.y());
        QVERIFY(moved.end.y() > line.end.y());
        QVERIFY(document.undo());
        QCOMPARE(document.resolvedAnnotation(2).end, line.end);
        QVERIFY(document.redo());
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);

        document.remove(1);
        QVERIFY(!document.annotations().at(2).endAnchor);
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.undo());
        QVERIFY(document.annotations().at(2).endAnchor);
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.redo());
        QCOMPARE(document.resolvedAnnotation(2).end, moved.end);
        QVERIFY(document.undo());

        document.beginEdit(2);
        document.moveEdit({0, -30}, image, {}, false);
        document.finishEdit();
        QVERIFY(document.annotations().at(2).startAnchor->direction);
        QVERIFY(document.undo());
        QVERIFY(!document.annotations().at(2).startAnchor->direction);
    }
    void selectsTextAtItsFrameWhileKeepingTheContentHitArea()
    {
        AnnotationDocument document;
        const QRectF imageBounds(0, 0, 300, 180);
        document.setGeometry(imageBounds, imageBounds);
        document.begin(AnnotationTool::Text, {40, 40});
        document.finishText(QStringLiteral("Text frame"));

        const auto toView = QTransform::fromScale(1.5, 1.5);
        const auto toDocument = toView.inverted();
        const auto frame = document.selectionFrame(0, toView);
        const auto pick = [&](QPointF point) { return document.hitTestForSelection(toDocument.map(point), toView); };
        for (const auto point : {frame.topLeft(), frame.topRight(), frame.bottomLeft(), frame.bottomRight(),
                 QPointF(frame.center().x(), frame.top()), QPointF(frame.center().x(), frame.bottom()),
                 QPointF(frame.left(), frame.center().y()), QPointF(frame.right(), frame.center().y())}) {
            QCOMPARE(pick(point), std::optional<qsizetype>(0));
        }
        QVERIFY(!pick(frame.center()));
        QVERIFY(!pick(QPointF(frame.center().x(), frame.top() + 4)));
        QVERIFY(!pick(QPointF(frame.center().x(), frame.top() - 4)));
        const auto center = toDocument.map(frame.center());
        QCOMPARE(document.hitTest(center), std::optional<qsizetype>(0));
        QCOMPARE(document.hitTest(QRectF(center - QPointF(1, 1), QSizeF(2, 2))), QList<qsizetype>{0});
    }
    void recolorsTextDraftAndAnnotationWithoutChangingDrawingDefaults()
    {
        QImage image(240, 120, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.style().color = Qt::red;
        document.begin(AnnotationTool::Text, {15, 20});
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::red)));
        document.setTextDraftColor(Qt::green);
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::green)));
        document.finishText(QStringLiteral("Recolor"));
        QVERIFY(!document.textDraftColor());
        QCOMPARE(document.annotations().first().color, QColor(Qt::green));
        const auto original = document.render(image);

        QVERIFY(document.setAnnotationColor(0, Qt::blue));
        const auto recolored = document.render(image);
        QVERIFY(recolored != original);
        QVERIFY(!document.setAnnotationColor(0, Qt::blue));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), recolored);

        document.begin(AnnotationTool::Text, {15, 70});
        QCOMPARE(document.textDraftColor(), std::optional(QColor(Qt::red)));
        document.finishText(QStringLiteral("Next mark"));
        QCOMPARE(document.annotations().last().color, QColor(Qt::red));
    }
    void recolorsOneTextStrokeWithoutChangingTheNextText()
    {
        QImage image(240, 130, QImage::Format_RGB32);
        image.fill(Qt::black);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        QCOMPARE(document.textStroke(std::nullopt).color, QColor(Qt::white));
        const TextStrokeStyle defaults{.enabled = true, .color = Qt::white, .width = 3};
        QVERIFY(document.setTextStroke(std::nullopt, defaults));
        document.begin(AnnotationTool::Text, {25, 25});
        document.finishText(QStringLiteral("First mark"));
        const auto whiteStroke = document.render(image);

        const TextStrokeStyle blue{.enabled = true, .color = Qt::blue, .width = 3};
        QVERIFY(document.setTextStroke(0, blue));
        const auto blueStroke = document.render(image);
        QVERIFY(blueStroke != whiteStroke);
        QVERIFY(!document.setTextStroke(0, blue));
        QCOMPARE(document.textStroke(std::nullopt), defaults);
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), whiteStroke);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), blueStroke);

        document.begin(AnnotationTool::Text, {25, 75});
        document.finishText(QStringLiteral("Second mark"));
        QCOMPARE(document.textStroke(0), blue);
        QCOMPARE(document.textStroke(1), defaults);
        QCOMPARE(document.annotations().first().color, defaultAnnotationColor);
    }
    void changesArrowWidthWithoutChangingItsLinksOrDrawingDefaults()
    {
        QImage image(240, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Rectangle, {20, 30});
        document.end({60, 70}, image);
        document.style().arrowForm = ArrowForm::Big;
        document.begin(AnnotationTool::Arrow, {60, 50});
        document.end({180, 50}, image);
        const auto arrow = document.resolvedAnnotation(1);
        const auto original = document.render(image);
        QVERIFY(arrow.startAnchor);

        QVERIFY(document.setAnnotationSize(1, 18));
        const auto updated = document.resolvedAnnotation(1);
        const auto resized = document.render(image);
        QVERIFY(resized != original);
        QCOMPARE(updated.size, 18);
        QCOMPARE(updated.arrowForm, ArrowForm::Big);
        QCOMPARE(updated.startAnchor, arrow.startAnchor);
        QCOMPARE(updated.start, arrow.start);
        QCOMPARE(updated.end, arrow.end);
        QCOMPARE(document.size(AnnotationTool::Arrow), 4);
        QVERIFY(!document.setAnnotationSize(1, 18));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), resized);
    }
    void resamplesRotatedMosaicsFromTheirDestination()
    {
        QImage image(200, 160, QImage::Format_RGB32);
        image.fill(Qt::red);
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 100; x < image.width(); ++x) image.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
        }
        AnnotationDocument document;
        document.setGeometry(image.rect(), image.rect());
        document.begin(AnnotationTool::Mosaic, {16, 25});
        document.end({46, 55}, image);
        const auto original = document.render(image);
        QCOMPARE(document.annotations().first().mosaic.pixelColor(0, 0), QColor(Qt::red));

        QTransform turn;
        turn.translate(95, 50).rotate(180).translate(-95, -50);
        document.beginEdit(0);
        document.transformEdit(turn, image);
        document.finishEdit();
        const auto rotated = document.render(image);
        const auto average = rotated.pixelColor(160, 58);
        QVERIFY(average.red() > 10 && average.red() < 245);
        QCOMPARE(average.red(), average.green());
        QCOMPARE(average, rotated.pixelColor(161, 58));
        QVERIFY(document.undo());
        QCOMPARE(document.render(image), original);
        QVERIFY(document.redo());
        QCOMPARE(document.render(image), rotated);
    }
    void rendersNewAnnotationFormsAndLaserTrail()
    {
        QImage base(240, 180, QImage::Format_RGB32);
        base.fill(QColor(220, 180, 140));
        AnnotationDocument doc;
        doc.setGeometry(QRectF(0, 0, 240, 180), QRectF(0, 0, 240, 180));

        // 1. Arrow forms (Big, Fun, Double, Annot)
        for (const auto form : {ArrowForm::Default, ArrowForm::Big, ArrowForm::Fun, ArrowForm::Double, ArrowForm::Annot}) {
            doc.style().arrowForm = form;
            doc.begin(AnnotationTool::Arrow, QPointF(20, 20), false);
            doc.end(QPointF(120, 40), base);
        }
        QCOMPARE(doc.annotations().size(), 5);

        // 2. Line / annotation forms (Dimension, Bubble, Burst, Angle, Wave)
        for (const auto form : {LineForm::Dimension, LineForm::Bubble, LineForm::Burst, LineForm::Angle, LineForm::Wave}) {
            doc.style().lineForm = form;
            doc.begin(AnnotationTool::Line, QPointF(30, 60), false);
            doc.end(QPointF(150, 130), base);
        }
        QCOMPARE(doc.annotations().size(), 10);

        // 3. Pen forms (Marker & Soft)
        doc.style().penForm = PenForm::Marker;
        doc.style().penOpacity = 50;
        doc.begin(AnnotationTool::Pen, QPointF(10, 10), false);
        doc.move(QPointF(60, 15));
        doc.end(QPointF(100, 25), base);
        doc.style().penForm = PenForm::Soft;
        doc.begin(AnnotationTool::Pen, QPointF(10, 40), false);
        doc.move(QPointF(50, 45));
        doc.end(QPointF(95, 55), base);

        // 4. Emoji number & Text stroke
        QCOMPARE(CaptureAnnotation::serialEmojis().size(), 28);
        doc.style().numberForm = NumberForm::Emoji;
        doc.style().numberEmoji = CaptureAnnotation::serialEmojis().first();
        doc.begin(AnnotationTool::Number, QPointF(200, 30), false);
        doc.end(QPointF(200, 30), base);

        doc.style().textStroke = {.enabled = true, .color = Qt::black, .width = 2};
        doc.begin(AnnotationTool::Text, QPointF(40, 140), false);
        doc.finishText(QStringLiteral("Zi-Snap"));

        const QImage rendered = doc.render(base);
        QCOMPARE(rendered.size(), base.size());
        QVERIFY(rendered != base);

        // 5. LaserTrail decay & rendering
        LaserTrail trail;
        trail.addPoint(QPointF(10, 10), 1000);
        trail.addPoint(QPointF(40, 25), 1050);
        trail.addPoint(QPointF(80, 40), 1100);
        QVERIFY(trail.visible(1200));
        QImage canvas(120, 80, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        {
            QPainter painter(&canvas);
            trail.paint(painter, QColor("#ff3d41"), 6.0, 1200);
        }
        QVERIFY(canvas.pixelColor(40, 25).alpha() > 0);
        trail.prune(2000);
        QVERIFY(!trail.visible(2000));
    }

    void updatesLiveTextDraftAndExistingTextTypography()
    {
        AnnotationDocument doc;
        doc.setGeometry(QRectF(0, 0, 320, 200), QRectF(0, 0, 320, 200));
        QCOMPARE(doc.size(AnnotationTool::Text), 24);
        doc.begin(AnnotationTool::Text, QPointF(40, 60), false);
        QCOMPARE(doc.textDraftSize(), std::optional<int>(24));
        doc.setTextDraftSize(36);
        doc.setTextDraftBold(true);
        doc.setTextDraftItalic(true);
        QCOMPARE(doc.textDraftSize(), std::optional<int>(36));
        doc.finishText(QStringLiteral("Hello"));
        QCOMPARE(doc.annotations().size(), 1);
        QCOMPARE(doc.annotations().first().size, 36);
        QVERIFY(doc.annotations().first().bold);
        QVERIFY(doc.annotations().first().italic);

        QVERIFY(doc.setAnnotationBold(0, false));
        QVERIFY(doc.setAnnotationItalic(0, false));
        QVERIFY(!doc.annotations().first().bold);
        QVERIFY(!doc.annotations().first().italic);
        QVERIFY(doc.undo());
        QVERIFY(doc.annotations().first().italic);
        QVERIFY(doc.undo());
        QVERIFY(doc.annotations().first().bold);
    }

    void rendersTrueGaussianBlurAndTogglesExistingMosaicUndoably()
    {
        QImage base(160, 120, QImage::Format_RGB32);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) {
                base.setPixelColor(x, y, x < 80 ? QColor(255, 0, 0) : QColor(0, 0, 255));
            }
        }
        AnnotationDocument doc;
        doc.setGeometry(QRectF(0, 0, 160, 120), QRectF(0, 0, 160, 120));
        doc.style().blurred = true;
        doc.style().mosaicBlockSize = 16;
        doc.size(AnnotationTool::Mosaic) = 32;
        doc.begin(AnnotationTool::Mosaic, QPointF(40, 60), false);
        doc.move(QPointF(120, 60));
        doc.end(QPointF(120, 60), base);

        QCOMPARE(doc.annotations().size(), 1);
        QVERIFY(doc.annotations().first().blurred);
        const QImage gaussianRendered = doc.render(base);
        // Smooth transition across the red/blue boundary at x=80: red monotonically decreases while blue increases.
        const QColor leftEdge = gaussianRendered.pixelColor(76, 60);
        const QColor centerEdge = gaussianRendered.pixelColor(80, 60);
        const QColor rightEdge = gaussianRendered.pixelColor(84, 60);
        QVERIFY(leftEdge.red() > centerEdge.red() && centerEdge.red() > rightEdge.red());
        QVERIFY(leftEdge.blue() < centerEdge.blue() && centerEdge.blue() < rightEdge.blue());
        QVERIFY(centerEdge.red() > 40 && centerEdge.red() < 215);
        QVERIFY(centerEdge.blue() > 40 && centerEdge.blue() < 215);
        // Pixels outside the blur brush remain untouched.
        QCOMPARE(gaussianRendered.pixelColor(10, 10), QColor(255, 0, 0));
        QCOMPARE(gaussianRendered.pixelColor(150, 110), QColor(0, 0, 255));

        // Live toggle from Gaussian blur to pixel mosaic on an existing annotation is undoable.
        QVERIFY(doc.setAnnotationBlurred(0, false, base));
        QVERIFY(!doc.annotations().first().blurred);
        const QImage mosaicRendered = doc.render(base);
        QVERIFY(mosaicRendered != gaussianRendered);

        QVERIFY(doc.undo());
        QVERIFY(doc.annotations().first().blurred);
        QCOMPARE(doc.render(base), gaussianRendered);
    }

    void trimsImageHistoryWithinMemoryBudgetWhileKeepingLatestStep()
    {
        QImage base(400, 300, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) {
                base.setPixelColor(x, y, QColor((x * 3) % 255, (y * 5) % 255, (x + y) % 255));
            }
        }
        AnnotationDocument doc;
        doc.setGeometry(base.rect(), base.rect());
        doc.style().blurred = true;
        doc.style().mosaicBlockSize = 8;
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
        doc.end(QPointF(390, 290), base);
        QCOMPARE(doc.annotations().size(), 1);

        // Tight budget: force pruning when repeatedly resampling the large blur region.
        doc.setImageHistoryMemoryBudget(600 * 1024);
        for (int step = 0; step < 6; ++step) {
            doc.beginEdit(0);
            doc.moveEdit(QPointF(step % 2 == 0 ? 4 : -4, 0), base);
            doc.finishEdit();
        }
        QVERIFY(doc.imageHistoryBytes() <= 600 * 1024 || doc.undoCount() == 1);
        QVERIFY(doc.canUndo());
        const QImage beforeUndo = doc.render(base);
        QVERIFY(doc.undo());
        QVERIFY(doc.render(base) != beforeUndo);
        QVERIFY(doc.redo());
        QCOMPARE(doc.render(base), beforeUndo);

        // Budget of 0 still preserves the most recent undo step.
        doc.setImageHistoryMemoryBudget(0);
        QCOMPARE(doc.undoCount(), 1);
        QVERIFY(doc.canUndo());
    }

    void releasesErasedMosaicImagesAndEnforcesBudgetAcrossBlurToggleAndReplay()
    {
        QImage base(320, 240, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) {
                base.setPixelColor(x, y, QColor((x * 7) % 255, (y * 11) % 255, (x + y) % 255));
            }
        }
        AnnotationDocument doc;
        doc.setGeometry(base.rect(), base.rect());
        doc.style().blurred = true;
        doc.style().mosaicBlockSize = 8;

        // BUG-01: Erased annotations must transfer mosaic QImage into undo history and leave erased slot empty.
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
        doc.end(QPointF(310, 230), base);
        QCOMPARE(doc.annotations().size(), 1);
        const QImage withBlur = doc.render(base);
        const qint64 singleImageBytes = doc.annotations().first().mosaic.sizeInBytes();
        QVERIFY(singleImageBytes > 0);

        doc.remove(0);
        QVERIFY(doc.annotations().first().erased);
        QVERIFY(doc.annotations().first().mosaic.isNull());
        QCOMPARE(doc.imageHistoryBytes(), singleImageBytes);
        QCOMPARE(doc.render(base), base);

        // Undo restores the erased mosaic image; redo moves it back out of the erased annotation.
        QVERIFY(doc.undo());
        QVERIFY(!doc.annotations().first().erased);
        QVERIFY(!doc.annotations().first().mosaic.isNull());
        QCOMPARE(doc.render(base), withBlur);
        QVERIFY(doc.redo());
        QVERIFY(doc.annotations().first().erased);
        QVERIFY(doc.annotations().first().mosaic.isNull());

        // Erase via eraser gesture also clears the erased annotation image and recovers on undo.
        doc.begin(AnnotationTool::Mosaic, QPointF(20, 20), false);
        doc.end(QPointF(280, 200), base);
        const QImage withSecondBlur = doc.render(base);
        doc.begin(AnnotationTool::Eraser, QPointF(100, 100), false);
        doc.end(QPointF(120, 100), base);
        QVERIFY(doc.annotations()[1].erased);
        QVERIFY(doc.annotations()[1].mosaic.isNull());
        QVERIFY(doc.undo());
        QCOMPARE(doc.render(base), withSecondBlur);

        // Repeatedly adding and removing blurs under a tight budget must evict old erased images.
        doc.clear();
        const qint64 tightBudget = singleImageBytes + singleImageBytes / 2;
        doc.setImageHistoryMemoryBudget(tightBudget);
        for (int i = 0; i < 20; ++i) {
            doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
            doc.end(QPointF(310, 230), base);
            doc.remove(doc.annotations().size() - 1);
        }
        for (const auto& ann : doc.annotations()) {
            QVERIFY(ann.erased);
            QVERIFY(ann.mosaic.isNull());
        }
        QVERIFY(doc.imageHistoryBytes() <= tightBudget);

        // BUG-02A: Toggling blur/mosaic must evaluate budget AFTER replacing the active annotation image.
        doc.clear();
        doc.setImageHistoryMemoryBudget(tightBudget);
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
        doc.end(QPointF(310, 230), base);
        for (int i = 0; i < 20; ++i) {
            QVERIFY(doc.setAnnotationBlurred(0, i % 2 == 1, base));
            QVERIFY(doc.imageHistoryBytes() <= tightBudget || doc.undoCount() == 1);
        }

        // BUG-02B: Undo/redo replay must re-check budget while keeping the step just undone redoable.
        doc.clear();
        doc.setImageHistoryMemoryBudget(tightBudget);
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
        doc.end(QPointF(310, 230), base);
        doc.beginEdit(0);
        doc.moveEdit(QPointF(2, 0), base);
        doc.finishEdit();
        doc.begin(AnnotationTool::Mosaic, QPointF(12, 12), false);
        doc.end(QPointF(308, 228), base);
        QVERIFY(doc.undo());
        QVERIFY(doc.canRedo());
        QVERIFY(doc.imageHistoryBytes() <= tightBudget);
        QVERIFY(doc.redo());
        QVERIFY(doc.canUndo());
        QVERIFY(doc.imageHistoryBytes() <= tightBudget);
    }

    void rendersAllAnnotationTypesAndWatermarkEvenWhenUndoHistoryIsEvictedByBudget()
    {
        QImage base(320, 240, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < base.height(); ++y) {
            for (int x = 0; x < base.width(); ++x) {
                base.setPixelColor(x, y, (x + y) % 2 ? Qt::white : Qt::black);
            }
        }
        AnnotationDocument doc;
        doc.setGeometry(base.rect(), base.rect());
        doc.setImageHistoryMemoryBudget(1024);

        // Add rectangle, arrow, text, watermark, mosaic, and Gaussian blur.
        doc.style().color = Qt::red;
        doc.style().filled = true;
        doc.begin(AnnotationTool::Rectangle, QPointF(10, 10), false);
        doc.end(QPointF(50, 50), base);

        doc.style().color = Qt::green;
        doc.begin(AnnotationTool::Arrow, QPointF(60, 25), false);
        doc.end(QPointF(120, 25), base);

        doc.style().color = Qt::blue;
        doc.begin(AnnotationTool::Text, QPointF(130, 40), false);
        doc.finishText(QStringLiteral("TEST"));

        QVERIFY(doc.setWatermark(QStringLiteral("CONFIDENTIAL"), QColor(255, 0, 255), 24, 30, 60));

        doc.style().blurred = false;
        doc.style().mosaicBlockSize = 12;
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 70), false);
        doc.end(QPointF(140, 220), base);

        doc.style().blurred = true;
        doc.style().mosaicBlockSize = 12;
        doc.begin(AnnotationTool::Mosaic, QPointF(160, 70), false);
        doc.end(QPointF(300, 220), base);
        const qsizetype blurIdx = doc.annotations().size() - 1;

        // Trigger a large image edit + undo so tiny budget evicts undo_ down to empty while all marks remain on canvas.
        doc.beginEdit(blurIdx);
        doc.moveEdit(QPointF(4, 0), base);
        doc.finishEdit();
        QVERIFY(doc.undo());
        QVERIFY(!doc.canUndo());
        QVERIFY(doc.canRedo());
        QVERIFY(doc.hasVisibleAnnotations());
        QVERIFY(doc.hasRenderableAnnotations());

        const QImage rendered = doc.render(base);
        QImage painted = base.copy();
        {
            QPainter painter(&painted);
            doc.paint(painter, base, false);
        }
        QCOMPARE(rendered, painted);
        // Verify rectangle, mosaic, and Gaussian blur occlusion remain intact in exported pixels.
        QCOMPARE(rendered.pixelColor(30, 30), QColor(Qt::red));
        QCOMPARE(rendered.pixelColor(75, 145), rendered.pixelColor(76, 145));
        QVERIFY(rendered.pixelColor(75, 145) != base.pixelColor(75, 145));
        const QColor blurCenter = rendered.pixelColor(230, 145);
        QVERIFY(blurCenter.red() > 40 && blurCenter.red() < 215);

        // Watermark-only state: excluded from hasVisibleAnnotations() for overlay interaction, included in hasRenderableAnnotations().
        doc.clear();
        doc.setImageHistoryMemoryBudget(1024);
        QVERIFY(doc.setWatermark(QStringLiteral("ONLY-WM"), QColor(255, 0, 0), 28, 0, 80));
        // Add and undo a blur so undo_ is evicted to empty while the watermark remains.
        doc.style().blurred = true;
        doc.begin(AnnotationTool::Mosaic, QPointF(10, 10), false);
        doc.end(QPointF(200, 160), base);
        QVERIFY(doc.undo());
        QVERIFY(!doc.canUndo());
        QVERIFY(!doc.hasVisibleAnnotations());
        QVERIFY(doc.hasRenderableAnnotations());
        QVERIFY(doc.render(base) != base);

        // All annotations erased: neither visible nor renderable, render() shares base image directly.
        doc.clear();
        doc.style().blurred = true;
        doc.begin(AnnotationTool::Mosaic, QPointF(20, 20), false);
        doc.end(QPointF(120, 120), base);
        doc.remove(0);
        QVERIFY(!doc.hasVisibleAnnotations());
        QVERIFY(!doc.hasRenderableAnnotations());
        const QImage afterErase = doc.render(base);
        QCOMPARE(afterErase, base);
        QCOMPARE(afterErase.constBits(), base.constBits());
    }
};

} // namespace

QTEST_MAIN(CoreAnnotationTests)
#include "annotation_tests.moc"
