#include "translation_internal.h"
#include "ocr_service.h"
#include "offline_translation.h"

#include <compact_lang_det.h>

#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QSettings>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace {

const auto providerKey = QStringLiteral("translation/provider");
const auto endpointKey = QStringLiteral("translation/endpoint");
const auto targetKey = QStringLiteral("translation/target");
const auto quickSourceKey = QStringLiteral("translation/quickSource");
const auto quickTargetKey = QStringLiteral("translation/quickTarget");
const auto screenshotSourceKey = QStringLiteral("translation/screenshotSource");
const auto openAiEndpointKey = QStringLiteral("translation/openAiEndpoint");
const auto modelKey = QStringLiteral("translation/openAiModel");
const auto promptKey = QStringLiteral("translation/openAiPrompt");
const auto thinkingModeKey = QStringLiteral("translation/openAiThinkingMode");
const auto temperatureKey = QStringLiteral("translation/openAiTemperature");
const auto streamKey = QStringLiteral("translation/openAiStream");

bool isCodeLikeToken(QStringView token)
{
    if (token.isEmpty()) return false;
    bool hasHan = false;
    bool hasLower = false;
    bool hasInternalUpper = false;
    bool hasCodePunct = false;
    for (qsizetype i = 0; i < token.size(); ++i) {
        const QChar ch = token.at(i);
        if (ch.script() == QChar::Script_Han || ch.script() == QChar::Script_Hiragana
            || ch.script() == QChar::Script_Katakana || ch.script() == QChar::Script_Hangul) {
            hasHan = true;
            break;
        }
        if (ch.isLower()) hasLower = true;
        if (i > 0 && ch.isUpper()) hasInternalUpper = true;
        if (ch == u'/' || ch == u'\\' || ch == u'_' || ch == u':' || ch == u'{' || ch == u'}'
            || ch == u'[' || ch == u']' || ch == u'(' || ch == u')' || ch == u'=' || ch == u'`') {
            hasCodePunct = true;
        }
    }
    if (hasHan) return false;
    if (hasCodePunct) return true;
    if (token.startsWith(QStringLiteral("--")) || token.contains(QStringLiteral("::"))
        || token.contains(QStringLiteral("->")) || token.contains(QStringLiteral("=>"))) {
        return true;
    }
    // camelCase / PascalCase identifiers (e.g. OcrService, renderRichHtml)
    if (hasLower && hasInternalUpper) return true;
    // File names with extensions (e.g. text_tests.cpp, CAPABILITY_MAP.md, ZiSnap.app)
    const qsizetype dot = token.lastIndexOf(u'.');
    if (dot > 0 && dot + 1 < token.size() && token.size() - dot - 1 <= 5) {
        bool extAscii = true;
        for (qsizetype i = dot + 1; i < token.size(); ++i) {
            if (!token.at(i).isLetterOrNumber() || token.at(i).unicode() >= 128) {
                extAscii = false;
                break;
            }
        }
        if (extAscii) return true;
    }
    return false;
}

QString stripCodeForLanguageDetection(const QString& text)
{
    QString cleaned = OcrService::stripStyledMarkup(text);
    static const QRegularExpression codeSpanRe(QStringLiteral("`[^`]+`"));
    cleaned.remove(codeSpanRe);
    static const QRegularExpression urlRe(QStringLiteral("https?://\\S+"));
    cleaned.remove(urlRe);
    static const QRegularExpression wsRe(QStringLiteral("\\s+"));
    QStringList kept;
    for (const auto& token : cleaned.split(wsRe, Qt::SkipEmptyParts)) {
        if (!isCodeLikeToken(token)) kept.append(token);
    }
    return kept.join(u' ');
}

bool isChineseLanguage(const QString& code)
{
    return code == QStringLiteral("zh") || code.startsWith(QStringLiteral("zh-"));
}

} // namespace

QString TranslationDetail::detectedLanguage(const QString& text)
{
    const QString prose = stripCodeForLanguageDetection(text);
    const QString& sample = prose.isEmpty() ? text : prose;

    qsizetype han = 0;
    qsizetype latin = 0;
    qsizetype cyrillic = 0;
    bool kana = false;
    bool hangul = false;
    for (const auto character : sample.toUcs4()) {
        switch (QChar::script(character)) {
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana: kana = true; break;
        case QChar::Script_Hangul: hangul = true; break;
        case QChar::Script_Han: ++han; break;
        case QChar::Script_Latin: ++latin; break;
        case QChar::Script_Cyrillic: ++cyrillic; break;
        default: break;
        }
    }
    // Chinese prose mixed with English technical terms/acronyms carries ~3x information per Han char.
    if (!kana && !hangul && han >= 4 && han * 3 >= latin + cyrillic) {
        return QStringLiteral("zh");
    }

    const auto utf8 = sample.toUtf8();
    bool reliable = false;
    int validBytes = 0;
    const auto language = CLD2::DetectLanguageCheckUTF8(utf8.constData(), utf8.size(), true, &reliable, &validBytes);
    if (reliable) return QString::fromLatin1(CLD2::LanguageCode(language));

    // Adapt SnowAir's script detection for short OCR selections where CLD2 is unsure.
    if (kana) return QStringLiteral("ja");
    if (hangul) return QStringLiteral("ko");
    if (cyrillic > han && cyrillic > latin) return QStringLiteral("ru");
    if (han > 0 && han * 3 >= latin + cyrillic) return QStringLiteral("zh");
    if (latin > 0) return QStringLiteral("en");
    return {};
}

bool TranslationDetail::sameLanguage(const QString& source, const QString& target)
{
    return source == target || (isChineseLanguage(source) && isChineseLanguage(target));
}

TranslationService::TranslationService() : network_(new QNetworkAccessManager(this)) {}

TranslationService::TranslationService(QNetworkAccessManager& network) : network_(&network) {}

const QList<TranslationService::ProviderOption>& TranslationService::providers()
{
    static const QList<ProviderOption> options{
        {QStringLiteral("在线免配置（谷歌 → MyMemory）"), Provider::Online},
        {QStringLiteral("离线翻译（Firefox 本地模型）"), Provider::Offline},
        {QStringLiteral("LibreTranslate（自定义）"), Provider::LibreTranslate},
        {QStringLiteral("OpenAI 兼容"), Provider::OpenAI},
    };
    return options;
}

QString TranslationService::providerName(Provider provider)
{
    return std::ranges::find(providers(), provider, &ProviderOption::provider)->name;
}

QString TranslationService::Settings::activeEndpoint() const
{
    switch (provider) {
    case Provider::Online:
    case Provider::Offline: return {};
    case Provider::LibreTranslate: return endpoint.trimmed();
    case Provider::OpenAI: return openAiEndpoint.trimmed();
    }
    return {};
}

const QList<TranslationService::TargetLanguage>& TranslationService::targetLanguages()
{
    static const QList<TargetLanguage> languages{
        {QStringLiteral("中英自动互译"), QStringLiteral("auto")},
        {QStringLiteral("中文"), QStringLiteral("zh")}, {QStringLiteral("英语"), QStringLiteral("en")},
        {QStringLiteral("日语"), QStringLiteral("ja")}, {QStringLiteral("韩语"), QStringLiteral("ko")},
        {QStringLiteral("俄语"), QStringLiteral("ru")},
        {QStringLiteral("法语"), QStringLiteral("fr")}, {QStringLiteral("德语"), QStringLiteral("de")},
        {QStringLiteral("西班牙语"), QStringLiteral("es")},
    };
    return languages;
}

const QList<TranslationService::TargetLanguage>& TranslationService::sourceLanguages()
{
    static const auto languages = [] {
        auto options = targetLanguages();
        options.first().name = QStringLiteral("自动识别");
        return options;
    }();
    return languages;
}

QString TranslationService::defaultOpenAiPrompt()
{
    return QStringLiteral(
        "译文准确自然、符合目标语言习惯，避免生硬直译。"
        "保留代码、变量名、路径、链接、数字、品牌与产品名等无需翻译的内容；"
        "结合上下文恰当处理专业术语，保持原文语气与排版，不额外添加解释或注释。");
}

TranslationService::Settings TranslationService::loadSettings()
{
    const QSettings store;
    const bool migrated = store.contains(providerKey);
    const int value = migrated ? store.value(providerKey).toInt()
        : store.value(QStringLiteral("translation/screenshotProvider"),
                      store.value(QStringLiteral("translation/quickProvider"))).toInt();
    Settings settings;
    if (value == int(Provider::LibreTranslate)) settings.provider = Provider::LibreTranslate;
    if (migrated && value == int(Provider::OpenAI)) settings.provider = Provider::OpenAI;
    if (migrated && value == int(Provider::Offline)) settings.provider = Provider::Offline;
    settings.endpoint = store.value(endpointKey).toString();
    settings.openAiEndpoint = store.value(openAiEndpointKey).toString();
    settings.model = store.value(modelKey).toString();
    const auto savedPrompt = store.value(promptKey).toString().trimmed();
    settings.prompt = savedPrompt.isEmpty() ? defaultOpenAiPrompt() : savedPrompt;
    const int thinkingRaw = store.value(thinkingModeKey, int(ThinkingMode::AutoOff)).toInt();
    if (thinkingRaw >= int(ThinkingMode::AutoOff) && thinkingRaw <= int(ThinkingMode::ServerDefault)) {
        settings.thinkingMode = static_cast<ThinkingMode>(thinkingRaw);
    }
    const double tempRaw = store.value(temperatureKey, settings.temperature).toDouble();
    settings.temperature = tempRaw < 0.0 ? -1.0 : std::round(qBound(0.0, tempRaw, 2.0) * 10.0) / 10.0;
    settings.stream = store.value(streamKey, false).toBool();
    const auto readLanguage = [&](const QVariant& saved, const QList<TargetLanguage>& languages, QString& language) {
        const auto code = saved.toString();
        if (std::ranges::find(languages, code, &TargetLanguage::code) != languages.end()) language = code;
    };
    const bool legacyOnline = !migrated && settings.provider == Provider::Online;
    readLanguage(store.value(legacyOnline ? QStringLiteral("translation/youdaoTarget") : targetKey),
                 targetLanguages(), settings.target);
    if (!migrated && !store.contains(quickTargetKey) && settings.provider == Provider::LibreTranslate) {
        settings.quickTarget = settings.target;
    }
    readLanguage(store.value(quickTargetKey), targetLanguages(), settings.quickTarget);
    readLanguage(store.value(quickSourceKey), sourceLanguages(), settings.quickSource);
    readLanguage(store.value(screenshotSourceKey), sourceLanguages(), settings.screenshotSource);
    return settings;
}

bool TranslationService::saveSettings(const Settings& settings)
{
    QSettings store;
    store.setValue(providerKey, int(settings.provider));
    store.setValue(endpointKey, settings.endpoint.trimmed());
    store.setValue(targetKey, settings.target);
    store.setValue(quickSourceKey, settings.quickSource);
    store.setValue(quickTargetKey, settings.quickTarget);
    store.setValue(screenshotSourceKey, settings.screenshotSource);
    store.setValue(openAiEndpointKey, settings.openAiEndpoint.trimmed());
    store.setValue(modelKey, settings.model.trimmed());
    const auto prompt = settings.prompt.trimmed();
    store.setValue(promptKey, prompt.isEmpty() ? defaultOpenAiPrompt() : prompt);
    store.setValue(thinkingModeKey, int(settings.thinkingMode));
    const double normalizedTemp = settings.temperature < 0.0
        ? -1.0 : std::round(qBound(0.0, settings.temperature, 2.0) * 10.0) / 10.0;
    store.setValue(temperatureKey, normalizedTemp);
    store.setValue(streamKey, settings.stream);
    store.sync();
    return store.status() == QSettings::NoError;
}

QString TranslationService::endpointError(const QString& endpoint)
{
    const QUrl url(endpoint.trimmed(), QUrl::StrictMode);
    const bool loopback = url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("127.0.0.1")
        || url.host() == QStringLiteral("::1");
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || (url.scheme() != QStringLiteral("https") && !(loopback && url.scheme() == QStringLiteral("http")))) {
        return QStringLiteral("请输入 HTTPS 接口地址。本机服务也可以使用 HTTP。");
    }
    return {};
}

QUrl TranslationService::resolveOpenAiEndpoint(const QString& endpoint)
{
    QUrl url(endpoint.trimmed(), QUrl::StrictMode);
    if (!url.isValid()) return url;
    QString path = url.path();
    while (path.endsWith(u'/')) path.chop(1);
    if (path.endsWith(QStringLiteral("/chat/completions"), Qt::CaseInsensitive)
        || path.endsWith(QStringLiteral("/completions"), Qt::CaseInsensitive)) {
        url.setPath(path);
        return url;
    }
    url.setPath(path.isEmpty() ? QStringLiteral("/v1/chat/completions") : path + QStringLiteral("/chat/completions"));
    return url;
}

QString TranslationService::configurationError(const Settings& settings)
{
    if (settings.provider == Provider::Online) return {};
    if (settings.provider == Provider::Offline) {
        if (!OfflineTranslation::isPlatformSupported()) return OfflineTranslation::unsupportedReason();
        if (!OfflineTranslation::isAnyPackInstalled()) {
            return QStringLiteral("离线翻译语言包尚未下载，请先在「功能设置 → 识别与翻译」中下载离线语言包。");
        }
        return {};
    }
    const auto endpoint = settings.activeEndpoint();
    if (endpoint.isEmpty()) return QStringLiteral("请先配置 %1 接口。").arg(providerName(settings.provider));
    const auto error = endpointError(endpoint);
    if (!error.isEmpty()) return error;
    if (settings.provider == Provider::OpenAI && settings.model.trimmed().isEmpty()) {
        return QStringLiteral("请输入 OpenAI 兼容服务的模型 ID。");
    }
    return {};
}

void TranslationService::translate(const Settings& settings, const QString& key, const QString& text,
                                   const QStringList& parts, const QString& from, Progress progress,
                                   std::function<void(Output)> completed)
{
    using namespace TranslationDetail;
    auto source = from;
    auto target = settings.target;
    const bool autoSource = source == QStringLiteral("auto");
    const bool autoTarget = target == QStringLiteral("auto");
    const bool canReverse = isChineseLanguage(target) || target == QStringLiteral("en");
    if (autoSource && (autoTarget || canReverse)) {
        const auto detected = detectedLanguage(text);
        if (autoTarget || sameLanguage(detected, target)) source = detected;
    }
    if (autoTarget || (autoSource && canReverse && sameLanguage(source, target))) {
        if (source.isEmpty()) {
            completed({.error = unknownSourceError, .needsSource = true});
            return;
        }
        target = isChineseLanguage(source) ? QStringLiteral("en") : QStringLiteral("zh");
    }
    auto finish = [completed = std::move(completed), target](Output output) {
        output.target = target;
        completed(std::move(output));
    };
    if (sameLanguage(source, target)) {
        finish({.text = text, .parts = parts});
        return;
    }

    if (settings.provider == Provider::Online) {
        return translateOnline(parts.isEmpty() ? QStringList{text} : parts, source, target, std::move(progress), std::move(finish));
    }

    if (settings.provider == Provider::Offline) {
        if (source == QStringLiteral("auto")) {
            const auto detected = detectedLanguage(text);
            if (detected.isEmpty()) {
                finish({.error = unknownSourceError, .needsSource = true});
                return;
            }
            source = detected;
            if (sameLanguage(source, target)) {
                finish({.text = text, .parts = parts});
                return;
            }
        }
        const QString missing = OfflineTranslation::missingPackMessage(source, target);
        if (!missing.isEmpty()) {
            finish({.error = missing});
            return;
        }
        if (progress) progress(QStringLiteral("正在本地离线翻译…"));
        auto* watcher = new QFutureWatcher<OfflineTranslationResult>(&requests_);
        connect(watcher, &QFutureWatcher<OfflineTranslationResult>::finished, &requests_,
            [watcher, finish = std::move(finish)] {
                auto result = watcher->result();
                watcher->deleteLater();
                finish({std::move(result.text), std::move(result.parts), std::move(result.error)});
            });
        watcher->setFuture(QtConcurrent::run([source, target, text, parts] {
            return OfflineTranslation::translateSync(source, target, text, parts);
        }));
        return;
    }

    translateApi(settings, key, text, parts, source, target, std::move(progress), std::move(finish));
}

void TranslationService::requestQuick(const Settings& settings, const QString& source, const QString& key, Completed completed,
                                      Progress progress)
{
    const auto error = configurationError(settings);
    if (!error.isEmpty()) {
        completed({}, error);
        return;
    }
    const auto text = source.trimmed();
    if (text.isEmpty()) {
        completed({}, QStringLiteral("请输入或识别要翻译的文字。"));
        return;
    }
    auto config = settings;
    config.target = settings.quickTarget;
    translate(config, key, text, {}, config.quickSource, std::move(progress),
        [completed = std::move(completed)](Output output) { completed(output.text, output.error); });
}

void TranslationService::requestScreenshot(QImage image, QRect region, const OcrBackend* backend, OcrEngine engine, Settings settings,
                                           QString key, Progress progress, ScreenshotCompleted completed,
                                           std::function<void(const TextRecognition&)> recognized)
{
    const auto error = configurationError(settings);
    if (!error.isEmpty()) {
        completed({.error = error});
        return;
    }
    auto* watcher = new QFutureWatcher<TextRecognition>(this);
    connect(watcher, &QFutureWatcher<TextRecognition>::finished, this,
        [this, watcher, image, region, settings = std::move(settings), key = std::move(key), progress = std::move(progress),
         completed = std::move(completed), recognized = std::move(recognized)] {
            const auto result = watcher->result();
            watcher->deleteLater();
            if (recognized && result.error.isEmpty() && !result.text.trimmed().isEmpty()) recognized(result);
            translateScreenshot(result, settings, key, std::move(progress), std::move(completed), image, region);
        });
    watcher->setFuture(QtConcurrent::run([image, region, backend, engine] {
        return OcrService(backend).recognize(image.copy(region), engine);
    }));
}

void TranslationService::translateScreenshot(const TextRecognition& recognition, const Settings& settings, const QString& key,
                                             Progress progress, ScreenshotCompleted completed,
                                             const QImage& sourceImage, const QRect& sourceRegion)
{
    const auto configuration = configurationError(settings);
    if (!configuration.isEmpty()) {
        completed({.text = recognition.text, .error = configuration});
        return;
    }
    if (!recognition.error.isEmpty() || recognition.text.trimmed().isEmpty()) {
        completed({.error = recognition.error.isEmpty() ? QStringLiteral("没有识别到文字。") : recognition.error});
        return;
    }
    auto paragraphs = OcrService::paragraphs(recognition.lines);
    QStringList parts;
    const bool enableInlineMarkup = settings.provider == Provider::OpenAI && !sourceImage.isNull();
    const QColor pageBg = enableInlineMarkup ? OcrService::dominantBackground(sourceImage, sourceRegion) : QColor{};
    const QPoint origin = sourceRegion.isEmpty() ? QPoint() : sourceRegion.topLeft();
    for (const auto& paragraph : paragraphs) {
        if (enableInlineMarkup && !paragraph.spans.isEmpty()) {
            const auto style = OcrService::analyzeStyle(sourceImage, paragraph, paragraph.bounds.translated(origin), pageBg);
            parts.append(style.styledMarkup.isEmpty() ? paragraph.text : style.styledMarkup);
        } else {
            parts.append(paragraph.text);
        }
    }
    translate(settings, key, recognition.text, parts, settings.screenshotSource, std::move(progress),
        [original = recognition.text, paragraphs = std::move(paragraphs), completed = std::move(completed)](Output output) mutable {
            if (!output.error.isEmpty()) {
                completed({.text = original, .error = std::move(output.error), .needsSource = output.needsSource});
                return;
            }
            if (paragraphs.size() == output.parts.size()) {
                for (qsizetype i = 0; i < paragraphs.size(); ++i) paragraphs[i].text = std::move(output.parts[i]);
            } else {
                paragraphs.clear();
            }
            completed({.text = std::move(output.text), .paragraphs = std::move(paragraphs), .target = std::move(output.target)});
        });
}
