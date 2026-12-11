#pragma once

#include "platform/ocr_backend.h"

#include <QList>
#include <QObject>
#include <QStringList>

#include <functional>

class QNetworkAccessManager;

class TranslationService final : public QObject
{
public:
    using Completed = std::function<void(const QString& text, const QString& error)>;
    using Progress = std::function<void(const QString&)>;
    enum class Provider { Online = 0, LibreTranslate = 1, OpenAI = 2 };
    struct ProviderOption { QString name; Provider provider; };
    struct TargetLanguage { QString name; QString code; };
    struct Settings {
        QString endpoint;
        QString target = QStringLiteral("auto");
        Provider provider = Provider::Online;
        QString quickSource = QStringLiteral("auto");
        QString quickTarget = QStringLiteral("auto");
        QString screenshotSource = QStringLiteral("auto");
        QString openAiEndpoint;
        QString model;
        QString prompt;

        QString activeEndpoint() const;
    };
    struct ScreenshotResult {
        QString text;
        QList<OcrTextBlock> paragraphs;
        QString error;
        bool needsSource = false;
        QString target;
    };
    using ScreenshotCompleted = std::function<void(ScreenshotResult)>;

    TranslationService();
    explicit TranslationService(QNetworkAccessManager& network);
    static const QList<ProviderOption>& providers();
    static QString providerName(Provider provider);
    static const QList<TargetLanguage>& sourceLanguages();
    static const QList<TargetLanguage>& targetLanguages();
    static Settings loadSettings();
    static bool saveSettings(const Settings& settings);
    static QString endpointError(const QString& endpoint);
    static QString configurationError(const Settings& settings);
    void requestQuick(const Settings& settings, const QString& source, const QString& key, Completed completed,
                      Progress progress = {});
    void requestScreenshot(QImage image, QRect region, const OcrBackend* backend, OcrEngine engine, Settings settings,
                           QString key, Progress progress, ScreenshotCompleted completed,
                           std::function<void(const TextRecognition&)> recognized = {});
    void translateScreenshot(const TextRecognition& recognition, const Settings& settings, const QString& key,
                             Progress progress, ScreenshotCompleted completed);

private:
    struct Output {
        QString text;
        QStringList parts;
        QString error;
        bool needsSource = false;
        QString target;
    };
    void translate(const Settings& settings, const QString& key, const QString& text, const QStringList& parts,
                   const QString& from, Progress progress, std::function<void(Output)> completed);
    QNetworkAccessManager* network_;
    QObject requests_{this};
};
