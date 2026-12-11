#include "translation_key.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>

namespace {
std::wstring credentialTarget(const QString& endpoint)
{
    return (QStringLiteral("ZiSnap/translation/") + endpoint).toStdWString();
}
}

QString loadTranslationKey(const QString& endpoint)
{
    const auto target = credentialTarget(endpoint);
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) return {};
    const auto key = QString::fromUtf8(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
    CredFree(credential);
    return key;
}

bool saveTranslationKey(const QString& endpoint, const QString& key)
{
    auto target = credentialTarget(endpoint);
    if (key.isEmpty()) {
        return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    }
    auto bytes = key.toUtf8();
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = target.data();
    credential.CredentialBlobSize = DWORD(bytes.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&credential, 0);
}
#else
#include <QHash>

namespace {
QHash<QString, QString> translationKeys;
}

QString loadTranslationKey(const QString& endpoint)
{
    return translationKeys.value(endpoint);
}

bool saveTranslationKey(const QString& endpoint, const QString& key)
{
    if (key.isEmpty()) translationKeys.remove(endpoint);
    else translationKeys.insert(endpoint, key);
    return true;
}
#endif
