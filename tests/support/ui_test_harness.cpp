#include "ui_test_harness.h"

#include "platform/screen_capture.h"
#include "translation_key.h"

#include <QPainter>
#include <QTimer>

QImage scrollDocument;
QRect scrollArea;
int scrollOffset = 0;
int nextCaptureDelayMs = 0;
qreal scrollDpr = 1;
QMutex ocrMutex;
QImage recognizedImage;
TextRecognition recognitionResult;
std::shared_ptr<QSemaphore> recognitionGate;
QHash<QString, QString> testTranslationKeys;

namespace {

class EditorOcrBackend final : public OcrBackend
{
public:
    OcrEngine engine() const override { return OcrEngine::Vision; }
    QString unavailableReason() const override { return {}; }
    TextRecognition recognize(const QImage& image) const override
    {
        QMutexLocker lock(&ocrMutex);
        recognizedImage = image;
        const auto result = recognitionResult;
        const auto gate = recognitionGate;
        lock.unlock();
        if (gate) gate->acquire();
        return result;
    }
};

} // namespace

const OcrBackend* nativeOcrBackend()
{
    static const EditorOcrBackend backend;
    return &backend;
}

QString loadTranslationKey(const QString& endpoint)
{
    return testTranslationKeys.value(endpoint);
}

bool saveTranslationKey(const QString& endpoint, const QString& key)
{
    testTranslationKeys.insert(endpoint, key);
    return true;
}

bool excludeCaptureControls(QWidget&) { return true; }

bool setWindowMouseThrough(QWidget&, bool) { return true; }

void setWindowShadowEnabled(QWidget&, bool) {}

bool isForegroundAppFullscreen() { return false; }

bool scrollCaptureTarget()
{
    scrollOffset = qMin(scrollOffset + qRound(48 * scrollDpr),
                        scrollDocument.height() - qRound(scrollArea.height() * scrollDpr));
    return true;
}

void captureScreen(QScreen& screen, QObject& context, bool, std::function<void(ScreenCapture)> finished,
                   bool, const QList<QWidget*>&)
{
    QImage frame(screen.size() * scrollDpr, QImage::Format_RGB32);
    frame.fill(Qt::green);
    if (!scrollDocument.isNull()) {
        QPainter painter(&frame);
        painter.drawImage(scrollArea.topLeft() * scrollDpr, scrollDocument,
                          QRect(QPoint(0, scrollOffset), scrollArea.size() * scrollDpr));
    }
    frame.setDevicePixelRatio(scrollDpr);
    const int delay = std::exchange(nextCaptureDelayMs, 0);
    auto deliver = [finished = std::move(finished), frame = std::move(frame)]() mutable {
        finished({.image = std::move(frame)});
    };
    if (delay) QTimer::singleShot(delay, &context, std::move(deliver));
    else deliver();
}

#ifdef Q_OS_MACOS
bool accessibilityPermissionGranted = false;
int accessibilityPermissionRequests = 0;

bool hasWindowElementAccess() { return accessibilityPermissionGranted; }
bool requestWindowElementAccess()
{
    ++accessibilityPermissionRequests;
    return accessibilityPermissionGranted;
}
#endif

QImage patternedDocument(QSize size)
{
    QImage document(size, QImage::Format_RGB32);
    quint32 seed = 123;
    for (int y = 0; y < document.height(); ++y) {
        for (int x = 0; x < document.width(); ++x) {
            if (x % 13 == 0) seed = 1664525 * seed + 1013904223;
            const int gray = seed >> 24;
            document.setPixel(x, y, qRgb(gray, gray, gray));
        }
    }
    return document;
}

void drag(QWidget* widget, QPoint start, QPoint end)
{
    QTest::mousePress(widget, Qt::LeftButton, {}, start);
    QTest::mouseMove(widget, end);
    QTest::mouseRelease(widget, Qt::LeftButton, {}, end);
}

void hoverHistoryCard(QWidget& card)
{
    const auto point = card.rect().center();
    QEnterEvent enter(point, card.mapTo(card.window(), point), card.mapToGlobal(point));
    QApplication::sendEvent(&card, &enter);
}
