#include "translation_key.h"

#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace {

NSDictionary* keyQuery(const QString& endpoint)
{
    return @{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
             (__bridge id)kSecAttrService: @"io.github.zhang1253778.zisnap.translation",
             (__bridge id)kSecAttrAccount: endpoint.toNSString()};
}

} // namespace

QString loadTranslationKey(const QString& endpoint)
{
    NSMutableDictionary* query = [keyQuery(endpoint) mutableCopy];
    query[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef item = nullptr;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &item) != errSecSuccess) return {};
    auto* data = (__bridge_transfer NSData*)item;
    return QString::fromUtf8(static_cast<const char*>(data.bytes), qsizetype(data.length));
}

bool saveTranslationKey(const QString& endpoint, const QString& key)
{
    auto* query = keyQuery(endpoint);
    if (key.isEmpty()) {
        const auto status = SecItemDelete((__bridge CFDictionaryRef)query);
        return status == errSecSuccess || status == errSecItemNotFound;
    }
    const auto bytes = key.toUtf8();
    auto* data = [NSData dataWithBytes:bytes.constData() length:bytes.size()];
    auto* values = @{(__bridge id)kSecValueData: data};
    const auto status = SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)values);
    if (status != errSecItemNotFound) return status == errSecSuccess;
    NSMutableDictionary* item = [query mutableCopy];
    [item addEntriesFromDictionary:values];
    return SecItemAdd((__bridge CFDictionaryRef)item, nullptr) == errSecSuccess;
}
