#include "safe_archive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <cerrno>
#include <cstdio>
#endif

namespace SafeArchive {

namespace {

bool isCancelled(const ExtractOptions& options)
{
    return options.cancelled && options.cancelled->load(std::memory_order_relaxed);
}

uint16_t readLe16(const uint8_t* p)
{
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint64_t readLe64(const uint8_t* p)
{
    return uint64_t(readLe32(p)) | (uint64_t(readLe32(p + 4)) << 32);
}

uint32_t updateCrc32(uint32_t crc, const uint8_t* data, size_t len)
{
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

bool sanitizeRelativePath(const QString& raw, QString* cleaned)
{
    if (raw.isEmpty()) return false;
    QString normalized = raw;
    normalized.replace(u'\\', u'/');
    for (const QChar ch : normalized) {
        if (ch.unicode() < 0x20 || ch == u'\0') return false;
    }
    if (normalized.startsWith(u'/')) return false;
    if (normalized.size() >= 2 && normalized[1] == u':') return false;

    QStringList parts;
    for (const auto& segment : normalized.split(u'/', Qt::SkipEmptyParts)) {
        if (segment == QLatin1String(".")) continue;
        if (segment == QLatin1String("..")) return false;
        parts.append(segment);
    }
    if (parts.isEmpty()) return false;
    if (cleaned) *cleaned = parts.join(u'/');
    return true;
}

bool resolveSafeTarget(const QString& destDir, const QString& relativePath, QString* outPath, QString* error)
{
    QString cleanRel;
    if (!sanitizeRelativePath(relativePath, &cleanRel)) {
        if (error) *error = QStringLiteral("压缩包包含不安全路径：%1").arg(relativePath.left(120));
        return false;
    }
    const QString root = QDir::cleanPath(QFileInfo(destDir).absoluteFilePath());
    const QString candidate = QDir::cleanPath(QDir(root).filePath(cleanRel));
    if (candidate != root && !candidate.startsWith(root + u'/')) {
        if (error) *error = QStringLiteral("压缩包路径越界：%1").arg(relativePath.left(120));
        return false;
    }
    // Ensure no existing path component inside destDir is a symlink.
    const QStringList segments = cleanRel.split(u'/', Qt::SkipEmptyParts);
    QString current = root;
    for (const auto& seg : segments) {
        current = QDir(current).filePath(seg);
        const QFileInfo info(current);
        if (info.isSymLink()) {
            if (error) *error = QStringLiteral("拒绝写入符号链接路径：%1").arg(seg);
            return false;
        }
    }
    if (outPath) *outPath = candidate;
    return true;
}

bool writeNewFileChecked(const QString& destPath, const std::function<bool(QIODevice&)>& writer, QString* error)
{
    const QFileInfo info(destPath);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) *error = QStringLiteral("无法创建目标目录：%1").arg(info.absolutePath());
        return false;
    }
    QSaveFile save(destPath);
    if (!save.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("无法写入解压文件：%1").arg(save.errorString());
        return false;
    }
    if (!writer(save)) {
        save.cancelWriting();
        return false;
    }
    if (!save.commit()) {
        if (error) *error = QStringLiteral("保存解压文件失败：%1").arg(save.errorString());
        return false;
    }
    return true;
}

// Streaming RFC 1951 DEFLATE reader backed by QIODevice.
class BitReader
{
public:
    BitReader(QIODevice& device, qint64 limitBytes = -1)
        : device_(device), remaining_(limitBytes)
    {
    }

    bool readByte(uint8_t& out)
    {
        if (bitCount_ != 0) alignToByte();
        if (bitCount_ >= 8) {
            out = uint8_t(bitBuf_ & 0xFFu);
            bitBuf_ >>= 8;
            bitCount_ -= 8;
            return true;
        }
        return readRawByte(out);
    }

    bool readBytes(uint8_t* dst, size_t count)
    {
        for (size_t i = 0; i < count; ++i) {
            if (!readByte(dst[i])) return false;
        }
        return true;
    }

    bool peekBits(int n, uint32_t& out)
    {
        while (bitCount_ < n) {
            uint8_t byte = 0;
            if (!readRawByte(byte)) return false;
            bitBuf_ |= uint64_t(byte) << bitCount_;
            bitCount_ += 8;
        }
        out = uint32_t(bitBuf_ & ((uint64_t(1) << n) - 1));
        return true;
    }

    bool readBits(int n, uint32_t& out)
    {
        if (n == 0) {
            out = 0;
            return true;
        }
        if (!peekBits(n, out)) return false;
        bitBuf_ >>= n;
        bitCount_ -= n;
        return true;
    }

    void dropBits(int n)
    {
        bitBuf_ >>= n;
        bitCount_ -= n;
    }

    void alignToByte()
    {
        const int rem = bitCount_ & 7;
        if (rem > 0) {
            bitBuf_ >>= rem;
            bitCount_ -= rem;
        }
    }

    bool atEof()
    {
        if (bitCount_ >= 8) return false;
        if (pos_ < avail_) return false;
        if (remaining_ == 0) return true;
        return !refill();
    }

private:
    bool refill()
    {
        if (remaining_ == 0) return false;
        qint64 toRead = qint64(buf_.size());
        if (remaining_ > 0 && toRead > remaining_) toRead = remaining_;
        const qint64 got = device_.read(reinterpret_cast<char*>(buf_.data()), toRead);
        if (got <= 0) return false;
        if (remaining_ > 0) remaining_ -= got;
        pos_ = 0;
        avail_ = size_t(got);
        return true;
    }

    bool readRawByte(uint8_t& out)
    {
        if (pos_ >= avail_ && !refill()) return false;
        out = buf_[pos_++];
        return true;
    }

    QIODevice& device_;
    qint64 remaining_;
    std::array<uint8_t, 16384> buf_{};
    size_t pos_ = 0;
    size_t avail_ = 0;
    uint64_t bitBuf_ = 0;
    int bitCount_ = 0;
};

struct HuffmanTable
{
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<uint16_t> symbols;

    bool build(const uint8_t* lengths, int numSymbols)
    {
        count.fill(0);
        for (int i = 0; i < numSymbols; ++i) {
            if (lengths[i] > kMaxBits) return false;
            if (lengths[i] > 0) ++count[lengths[i]];
        }
        int left = 1;
        for (int bits = 1; bits <= kMaxBits; ++bits) {
            left <<= 1;
            left -= count[bits];
            if (left < 0) return false; // Over-subscribed
        }
        std::array<int, kMaxBits + 1> offsets{};
        int total = 0;
        for (int bits = 1; bits <= kMaxBits; ++bits) {
            offsets[bits] = total;
            total += count[bits];
        }
        symbols.assign(size_t(total), 0);
        for (int sym = 0; sym < numSymbols; ++sym) {
            const int len = lengths[sym];
            if (len > 0) symbols[size_t(offsets[len]++)] = uint16_t(sym);
        }
        return true;
    }

    bool decode(BitReader& reader, int& sym) const
    {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!reader.readBits(1, bit)) return false;
            code |= int(bit);
            const int c = count[len];
            if (code - c < first) {
                sym = symbols[size_t(index + (code - first))];
                return true;
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

using OutputSink = std::function<bool(const uint8_t*, size_t)>;

bool inflateStream(BitReader& reader, const OutputSink& sink, const ExtractOptions& options, QString* error)
{
    static const std::array<uint16_t, 29> lenBase{
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const std::array<uint8_t, 29> lenExtra{
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const std::array<uint16_t, 30> distBase{
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const std::array<uint8_t, 30> distExtra{
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static const std::array<uint8_t, 19> codeOrder{
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    static const auto fixedTables = [] {
        std::array<uint8_t, 288> litLens{};
        for (int i = 0; i <= 143; ++i) litLens[size_t(i)] = 8;
        for (int i = 144; i <= 255; ++i) litLens[size_t(i)] = 9;
        for (int i = 256; i <= 279; ++i) litLens[size_t(i)] = 7;
        for (int i = 280; i <= 287; ++i) litLens[size_t(i)] = 8;
        std::array<uint8_t, 32> distLens{};
        distLens.fill(5);
        std::pair<HuffmanTable, HuffmanTable> tables;
        tables.first.build(litLens.data(), 288);
        tables.second.build(distLens.data(), 32);
        return tables;
    }();

    constexpr size_t kWindowSize = 32768;
    constexpr size_t kWindowMask = kWindowSize - 1;
    std::vector<uint8_t> window(kWindowSize, 0);
    size_t winPos = 0;
    uint64_t totalOut = 0;
    std::array<uint8_t, 16384> outChunk{};
    size_t outLen = 0;

    auto flushOut = [&]() -> bool {
        if (outLen == 0) return true;
        if (isCancelled(options)) {
            if (error) *error = QStringLiteral("已取消解压。");
            return false;
        }
        const bool ok = sink(outChunk.data(), outLen);
        outLen = 0;
        return ok;
    };

    auto emitByte = [&](uint8_t b) -> bool {
        window[winPos] = b;
        winPos = (winPos + 1) & kWindowMask;
        ++totalOut;
        outChunk[outLen++] = b;
        if (outLen == outChunk.size()) return flushOut();
        return true;
    };

    uint32_t bfinal = 0;
    do {
        if (isCancelled(options)) {
            if (error) *error = QStringLiteral("已取消解压。");
            return false;
        }
        uint32_t btype = 0;
        if (!reader.readBits(1, bfinal) || !reader.readBits(2, btype)) {
            if (error) *error = QStringLiteral("压缩流提前结束。");
            return false;
        }
        if (btype == 0) {
            reader.alignToByte();
            uint8_t hdr[4]{};
            if (!reader.readBytes(hdr, 4)) {
                if (error) *error = QStringLiteral("非压缩块头损坏。");
                return false;
            }
            const uint16_t len = readLe16(hdr);
            const uint16_t nlen = readLe16(hdr + 2);
            if (uint16_t(len ^ 0xFFFFu) != nlen) {
                if (error) *error = QStringLiteral("非压缩块校验失败。");
                return false;
            }
            for (uint16_t i = 0; i < len; ++i) {
                uint8_t b = 0;
                if (!reader.readByte(b)) {
                    if (error) *error = QStringLiteral("非压缩块数据截断。");
                    return false;
                }
                if (!emitByte(b)) return false;
            }
        } else if (btype == 1 || btype == 2) {
            HuffmanTable dynLit;
            HuffmanTable dynDist;
            const HuffmanTable* litTable = &fixedTables.first;
            const HuffmanTable* distTable = &fixedTables.second;

            if (btype == 2) {
                uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!reader.readBits(5, hlit) || !reader.readBits(5, hdist) || !reader.readBits(4, hclen)) {
                    if (error) *error = QStringLiteral("动态 Huffman 头损坏。");
                    return false;
                }
                const int numLit = int(hlit) + 257;
                const int numDist = int(hdist) + 1;
                const int numCode = int(hclen) + 4;
                if (numLit > 286 || numDist > 30) {
                    if (error) *error = QStringLiteral("动态 Huffman 表长度非法。");
                    return false;
                }
                std::array<uint8_t, 19> codeLens{};
                for (int i = 0; i < numCode; ++i) {
                    uint32_t v = 0;
                    if (!reader.readBits(3, v)) {
                        if (error) *error = QStringLiteral("码长表截断。");
                        return false;
                    }
                    codeLens[codeOrder[size_t(i)]] = uint8_t(v);
                }
                HuffmanTable codeTable;
                if (!codeTable.build(codeLens.data(), 19)) {
                    if (error) *error = QStringLiteral("码长 Huffman 树非法。");
                    return false;
                }
                std::vector<uint8_t> lengths(size_t(numLit + numDist), 0);
                int idx = 0;
                while (idx < numLit + numDist) {
                    int sym = 0;
                    if (!codeTable.decode(reader, sym)) {
                        if (error) *error = QStringLiteral("码长解码失败。");
                        return false;
                    }
                    if (sym < 16) {
                        lengths[size_t(idx++)] = uint8_t(sym);
                    } else {
                        uint8_t repeatVal = 0;
                        int repeatCount = 0;
                        uint32_t extra = 0;
                        if (sym == 16) {
                            if (idx == 0 || !reader.readBits(2, extra)) {
                                if (error) *error = QStringLiteral("码长重复编码非法。");
                                return false;
                            }
                            repeatVal = lengths[size_t(idx - 1)];
                            repeatCount = 3 + int(extra);
                        } else if (sym == 17) {
                            if (!reader.readBits(3, extra)) {
                                if (error) *error = QStringLiteral("码长零重复编码非法。");
                                return false;
                            }
                            repeatCount = 3 + int(extra);
                        } else if (sym == 18) {
                            if (!reader.readBits(7, extra)) {
                                if (error) *error = QStringLiteral("码长长零重复编码非法。");
                                return false;
                            }
                            repeatCount = 11 + int(extra);
                        } else {
                            if (error) *error = QStringLiteral("未知码长符号。");
                            return false;
                        }
                        if (idx + repeatCount > numLit + numDist) {
                            if (error) *error = QStringLiteral("码长表越界。");
                            return false;
                        }
                        for (int r = 0; r < repeatCount; ++r) lengths[size_t(idx++)] = repeatVal;
                    }
                }
                if (lengths[256] == 0
                    || !dynLit.build(lengths.data(), numLit)
                    || !dynDist.build(lengths.data() + numLit, numDist)) {
                    if (error) *error = QStringLiteral("动态 Huffman 树构建失败。");
                    return false;
                }
                litTable = &dynLit;
                distTable = &dynDist;
            }

            while (true) {
                int sym = 0;
                if (!litTable->decode(reader, sym)) {
                    if (error) *error = QStringLiteral("压缩数据 Huffman 解码失败。");
                    return false;
                }
                if (sym < 256) {
                    if (!emitByte(uint8_t(sym))) return false;
                } else if (sym == 256) {
                    break;
                } else if (sym <= 285) {
                    const size_t lidx = size_t(sym - 257);
                    uint32_t extra = 0;
                    if (lenExtra[lidx] > 0 && !reader.readBits(lenExtra[lidx], extra)) {
                        if (error) *error = QStringLiteral("长度扩展位截断。");
                        return false;
                    }
                    const int matchLen = int(lenBase[lidx]) + int(extra);
                    int distSym = 0;
                    if (!distTable->decode(reader, distSym) || distSym >= 30) {
                        if (error) *error = QStringLiteral("距离符号解码失败。");
                        return false;
                    }
                    uint32_t distEx = 0;
                    if (distExtra[size_t(distSym)] > 0 && !reader.readBits(distExtra[size_t(distSym)], distEx)) {
                        if (error) *error = QStringLiteral("距离扩展位截断。");
                        return false;
                    }
                    const uint32_t dist = uint32_t(distBase[size_t(distSym)]) + distEx;
                    if (dist == 0 || dist > kWindowSize || uint64_t(dist) > totalOut) {
                        if (error) *error = QStringLiteral("压缩流回溯距离非法。");
                        return false;
                    }
                    for (int m = 0; m < matchLen; ++m) {
                        const uint8_t b = window[(winPos - dist) & kWindowMask];
                        if (!emitByte(b)) return false;
                    }
                } else {
                    if (error) *error = QStringLiteral("非法的 DEFLATE 符号。");
                    return false;
                }
            }
        } else {
            if (error) *error = QStringLiteral("非法的 DEFLATE 块类型。");
            return false;
        }
    } while (!bfinal);

    return flushOut();
}

bool decodeGzipToSink(QIODevice& input, const OutputSink& sink, const ExtractOptions& options, QString* error)
{
    BitReader reader(input);
    qint64 totalWritten = 0;
    int members = 0;

    while (!reader.atEof()) {
        uint8_t header[10]{};
        if (!reader.readBytes(header, 10)) {
            if (error) *error = QStringLiteral("GZIP 文件头损坏。");
            return false;
        }
        if (header[0] != 0x1Fu || header[1] != 0x8Bu || header[2] != 8u) {
            if (error) *error = QStringLiteral("无效的 GZIP 格式头。");
            return false;
        }
        const uint8_t flags = header[3];
        if (flags & 0xE0u) {
            if (error) *error = QStringLiteral("不支持的 GZIP 保留标志。");
            return false;
        }
        if (flags & 0x04u) { // FEXTRA
            uint8_t xlenBuf[2]{};
            if (!reader.readBytes(xlenBuf, 2)) {
                if (error) *error = QStringLiteral("GZIP 扩展字段截断。");
                return false;
            }
            const uint16_t xlen = readLe16(xlenBuf);
            for (uint16_t i = 0; i < xlen; ++i) {
                uint8_t dummy = 0;
                if (!reader.readByte(dummy)) {
                    if (error) *error = QStringLiteral("GZIP 扩展字段截断。");
                    return false;
                }
            }
        }
        auto skipCString = [&]() -> bool {
            uint8_t b = 1;
            while (b != 0) {
                if (!reader.readByte(b)) return false;
            }
            return true;
        };
        if ((flags & 0x08u) && !skipCString()) { // FNAME
            if (error) *error = QStringLiteral("GZIP 文件名字段截断。");
            return false;
        }
        if ((flags & 0x10u) && !skipCString()) { // FCOMMENT
            if (error) *error = QStringLiteral("GZIP 注释字段截断。");
            return false;
        }
        if (flags & 0x02u) { // FHCRC
            uint8_t hcrc[2]{};
            if (!reader.readBytes(hcrc, 2)) {
                if (error) *error = QStringLiteral("GZIP 头校验字段截断。");
                return false;
            }
        }

        uint32_t crc = 0;
        uint32_t memberSize = 0;
        const bool ok = inflateStream(
            reader,
            [&](const uint8_t* data, size_t len) {
                totalWritten += qint64(len);
                if (options.maxTotalBytes > 0 && totalWritten > options.maxTotalBytes) {
                    if (error) *error = QStringLiteral("解压内容超过安全大小上限。");
                    return false;
                }
                crc = updateCrc32(crc, data, len);
                memberSize += uint32_t(len);
                return sink(data, len);
            },
            options,
            error);
        if (!ok) return false;

        reader.alignToByte();
        uint8_t trailer[8]{};
        if (!reader.readBytes(trailer, 8)) {
            if (error) *error = QStringLiteral("GZIP 尾部校验数据截断。");
            return false;
        }
        const uint32_t expectedCrc = readLe32(trailer);
        const uint32_t expectedSize = readLe32(trailer + 4);
        if (crc != expectedCrc || memberSize != expectedSize) {
            if (error) *error = QStringLiteral("GZIP 数据校验失败（文件可能已损坏）。");
            return false;
        }
        ++members;
    }

    if (members == 0) {
        if (error) *error = QStringLiteral("GZIP 文件为空。");
        return false;
    }
    return true;
}

bool parseTarOctal(const uint8_t* field, size_t len, uint64_t& value)
{
    // Support GNU binary base-256 size extension (high bit set).
    if (len > 0 && (field[0] & 0x80u)) {
        if (field[0] & 0x40u) return false; // negative
        uint64_t v = field[0] & 0x7Fu;
        for (size_t i = 1; i < len; ++i) {
            if (v > (std::numeric_limits<uint64_t>::max() >> 8)) return false;
            v = (v << 8) | field[i];
        }
        value = v;
        return true;
    }
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) ++i;
    uint64_t v = 0;
    while (i < len && field[i] != ' ' && field[i] != '\0') {
        if (field[i] < '0' || field[i] > '7') return false;
        v = (v << 3) | uint64_t(field[i] - '0');
        ++i;
    }
    value = v;
    return true;
}

QString parseTarString(const uint8_t* field, size_t len)
{
    size_t n = 0;
    while (n < len && field[n] != '\0') ++n;
    return QString::fromUtf8(reinterpret_cast<const char*>(field), int(n));
}

QString parsePaxPath(const QByteArray& paxData)
{
    qsizetype pos = 0;
    while (pos < paxData.size()) {
        const qsizetype sp = paxData.indexOf(' ', pos);
        if (sp <= pos) break;
        bool ok = false;
        const int recLen = QString::fromLatin1(paxData.mid(pos, sp - pos)).toInt(&ok);
        if (!ok || recLen <= (sp - pos) || pos + recLen > paxData.size()) break;
        const QByteArray record = paxData.mid(sp + 1, pos + recLen - (sp + 1));
        if (record.startsWith("path=")) {
            QByteArray val = record.mid(5);
            if (val.endsWith('\n')) val.chop(1);
            return QString::fromUtf8(val);
        }
        pos += recLen;
    }
    return {};
}

bool matchSimpleGlob(const QString& glob, const QString& text)
{
    const auto regex = QRegularExpression::fromWildcard(glob, Qt::CaseInsensitive, QRegularExpression::UnanchoredWildcardConversion);
    return QRegularExpression(QStringLiteral("\\A") + regex.pattern() + QStringLiteral("\\z"),
                              QRegularExpression::CaseInsensitiveOption)
        .match(text)
        .hasMatch();
}

} // namespace

bool replaceFileAtomically(const QString& stagedPath, const QString& destPath, QString* error)
{
#ifdef Q_OS_WIN
    const auto srcW = stagedPath.toStdWString();
    const auto dstW = destPath.toStdWString();
    if (MoveFileExW(srcW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    if (error) *error = QStringLiteral("无法原子替换文件：%1（错误码 %2）").arg(destPath).arg(GetLastError());
    return false;
#else
    const QByteArray src = QFile::encodeName(stagedPath);
    const QByteArray dst = QFile::encodeName(destPath);
    if (std::rename(src.constData(), dst.constData()) == 0) return true;
    if (error) {
        *error = QStringLiteral("无法保存文件 %1：%2").arg(destPath, QString::fromLocal8Bit(std::strerror(errno)));
    }
    return false;
#endif
}

bool extractGzip(const QString& gzPath, const QString& outPath, const ExtractOptions& options, QString* error)
{
    QFile inFile(gzPath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法打开压缩文件：%1").arg(inFile.errorString());
        return false;
    }
    return writeNewFileChecked(
        outPath,
        [&](QIODevice& out) {
            return decodeGzipToSink(
                inFile,
                [&](const uint8_t* data, size_t len) {
                    if (out.write(reinterpret_cast<const char*>(data), qint64(len)) != qint64(len)) {
                        if (error) *error = QStringLiteral("写入解压文件失败，请检查磁盘空间。");
                        return false;
                    }
                    return true;
                },
                options,
                error);
        },
        error);
}

bool extractTarGz(const QString& archivePath, const QString& destDir, const ExtractOptions& options, QString* error)
{
    if (!QDir().mkpath(destDir)) {
        if (error) *error = QStringLiteral("无法创建解压目录。");
        return false;
    }
    QFile inFile(archivePath);
    if (!inFile.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法打开压缩包：%1").arg(inFile.errorString());
        return false;
    }

    enum class TarState { Header, FileData, MetaData, SkipData, Padding };
    TarState state = TarState::Header;
    std::array<uint8_t, 512> headerBuf{};
    size_t headerPos = 0;
    uint64_t remainingData = 0;
    size_t remainingPad = 0;
    char metaType = 0;
    QByteArray metaBuf;
    QString pendingLongName;
    QString pendingPaxPath;
    std::unique_ptr<QSaveFile> activeFile;
    int entryCount = 0;
    qint64 extractedBytes = 0;
    bool finished = false;
    int zeroBlocks = 0;

    auto finishActiveFile = [&]() -> bool {
        if (!activeFile) return true;
        if (!activeFile->commit()) {
            if (error) *error = QStringLiteral("保存解压文件失败：%1").arg(activeFile->errorString());
            activeFile.reset();
            return false;
        }
        activeFile.reset();
        return true;
    };

    auto processHeader = [&]() -> bool {
        const bool allZero = std::all_of(headerBuf.begin(), headerBuf.end(), [](uint8_t b) { return b == 0; });
        if (allZero) {
            if (++zeroBlocks >= 2) finished = true;
            return true;
        }
        zeroBlocks = 0;

        uint64_t expectedChecksum = 0;
        if (!parseTarOctal(headerBuf.data() + 148, 8, expectedChecksum)) {
            if (error) *error = QStringLiteral("TAR 文件头校验字段无效。");
            return false;
        }
        uint64_t unsignedSum = 0;
        int64_t signedSum = 0;
        for (size_t i = 0; i < 512; ++i) {
            const uint8_t b = (i >= 148 && i < 156) ? uint8_t(' ') : headerBuf[i];
            unsignedSum += b;
            signedSum += int8_t(b);
        }
        if (unsignedSum != expectedChecksum && (signedSum < 0 || uint64_t(signedSum) != expectedChecksum)) {
            if (error) *error = QStringLiteral("TAR 文件头校验和不匹配。");
            return false;
        }

        uint64_t fileSize = 0;
        if (!parseTarOctal(headerBuf.data() + 124, 12, fileSize)) {
            if (error) *error = QStringLiteral("TAR 条目大小无效。");
            return false;
        }
        const char typeFlag = char(headerBuf[156]);
        QString name = parseTarString(headerBuf.data(), 100);
        const QString prefix = parseTarString(headerBuf.data() + 345, 155);
        if (!prefix.isEmpty() && std::memcmp(headerBuf.data() + 257, "ustar", 5) == 0) {
            name = prefix + u'/' + name;
        }
        if (!pendingLongName.isEmpty()) {
            name = pendingLongName;
            pendingLongName.clear();
        }
        if (!pendingPaxPath.isEmpty()) {
            name = pendingPaxPath;
            pendingPaxPath.clear();
        }

        const size_t pad = (fileSize % 512 == 0) ? 0 : size_t(512 - (fileSize % 512));

        if (typeFlag == 'L' || typeFlag == 'x' || typeFlag == 'g') {
            if (fileSize > 1024 * 1024) {
                if (error) *error = QStringLiteral("TAR 扩展头过大。");
                return false;
            }
            metaType = typeFlag;
            metaBuf.clear();
            metaBuf.reserve(int(fileSize));
            remainingData = fileSize;
            remainingPad = pad;
            state = fileSize > 0 ? TarState::MetaData : (pad > 0 ? TarState::Padding : TarState::Header);
            return true;
        }

        if (++entryCount > options.maxEntries) {
            if (error) *error = QStringLiteral("压缩包条目数量超过安全上限。");
            return false;
        }

        if (typeFlag == '5') {
            QString targetDir;
            if (!resolveSafeTarget(destDir, name, &targetDir, error)) return false;
            if (!QDir().mkpath(targetDir)) {
                if (error) *error = QStringLiteral("无法创建目录：%1").arg(targetDir);
                return false;
            }
            remainingData = fileSize;
            remainingPad = pad;
            state = fileSize > 0 ? TarState::SkipData : (pad > 0 ? TarState::Padding : TarState::Header);
            return true;
        }

        if (typeFlag == '0' || typeFlag == '\0') {
            QString targetPath;
            if (!resolveSafeTarget(destDir, name, &targetPath, error)) return false;
            if (options.maxTotalBytes > 0 && (fileSize > uint64_t(options.maxTotalBytes)
                                              || extractedBytes + qint64(fileSize) > options.maxTotalBytes)) {
                if (error) *error = QStringLiteral("解压内容超过安全大小上限。");
                return false;
            }
            const QFileInfo info(targetPath);
            if (!QDir().mkpath(info.absolutePath())) {
                if (error) *error = QStringLiteral("无法创建目标目录：%1").arg(info.absolutePath());
                return false;
            }
            activeFile = std::make_unique<QSaveFile>(targetPath);
            if (!activeFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                if (error) *error = QStringLiteral("无法写入解压文件：%1").arg(activeFile->errorString());
                activeFile.reset();
                return false;
            }
            remainingData = fileSize;
            remainingPad = pad;
            if (fileSize == 0) {
                if (!finishActiveFile()) return false;
                state = pad > 0 ? TarState::Padding : TarState::Header;
            } else {
                state = TarState::FileData;
            }
            return true;
        }

        // Safely skip symlinks, hardlinks, FIFOs, device nodes, and vendor metadata entries.
        remainingData = fileSize;
        remainingPad = pad;
        state = fileSize > 0 ? TarState::SkipData : (pad > 0 ? TarState::Padding : TarState::Header);
        return true;
    };

    const bool ok = decodeGzipToSink(
        inFile,
        [&](const uint8_t* data, size_t len) {
            size_t offset = 0;
            while (offset < len && !finished) {
                if (state == TarState::Header) {
                    const size_t take = std::min(len - offset, 512 - headerPos);
                    std::memcpy(headerBuf.data() + headerPos, data + offset, take);
                    headerPos += take;
                    offset += take;
                    if (headerPos == 512) {
                        headerPos = 0;
                        if (!processHeader()) return false;
                    }
                } else if (state == TarState::FileData) {
                    const size_t take = size_t(std::min<uint64_t>(len - offset, remainingData));
                    if (activeFile->write(reinterpret_cast<const char*>(data + offset), qint64(take)) != qint64(take)) {
                        if (error) *error = QStringLiteral("写入解压文件失败，请检查磁盘空间。");
                        return false;
                    }
                    extractedBytes += qint64(take);
                    remainingData -= take;
                    offset += take;
                    if (remainingData == 0) {
                        if (!finishActiveFile()) return false;
                        state = remainingPad > 0 ? TarState::Padding : TarState::Header;
                    }
                } else if (state == TarState::MetaData) {
                    const size_t take = size_t(std::min<uint64_t>(len - offset, remainingData));
                    metaBuf.append(reinterpret_cast<const char*>(data + offset), int(take));
                    remainingData -= take;
                    offset += take;
                    if (remainingData == 0) {
                        if (metaType == 'L') {
                            while (metaBuf.endsWith('\0')) metaBuf.chop(1);
                            pendingLongName = QString::fromUtf8(metaBuf);
                        } else if (metaType == 'x') {
                            const QString paxPath = parsePaxPath(metaBuf);
                            if (!paxPath.isEmpty()) pendingPaxPath = paxPath;
                        }
                        metaBuf.clear();
                        state = remainingPad > 0 ? TarState::Padding : TarState::Header;
                    }
                } else if (state == TarState::SkipData) {
                    const size_t take = size_t(std::min<uint64_t>(len - offset, remainingData));
                    remainingData -= take;
                    offset += take;
                    if (remainingData == 0) {
                        state = remainingPad > 0 ? TarState::Padding : TarState::Header;
                    }
                } else if (state == TarState::Padding) {
                    const size_t take = std::min(len - offset, remainingPad);
                    remainingPad -= take;
                    offset += take;
                    if (remainingPad == 0) state = TarState::Header;
                }
            }
            return true;
        },
        options,
        error);

    if (!ok) {
        if (activeFile) activeFile->cancelWriting();
        return false;
    }
    if (activeFile || state != TarState::Header || headerPos != 0) {
        if (activeFile) activeFile->cancelWriting();
        if (error) *error = QStringLiteral("TAR 归档数据不完整。");
        return false;
    }
    return true;
}

namespace {

struct ZipEntry
{
    QString name;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint64_t compressedSize = 0;
    uint64_t uncompressedSize = 0;
    uint64_t localHeaderOffset = 0;
    bool isDirectory = false;
    bool isSymlink = false;
};

bool readZipCentralDirectory(QFile& file, std::vector<ZipEntry>& entries, int maxEntries, QString* error)
{
    const qint64 fileSize = file.size();
    if (fileSize < 22) {
        if (error) *error = QStringLiteral("ZIP 文件过小或损坏。");
        return false;
    }
    const qint64 searchLen = std::min<qint64>(fileSize, 65535 + 22);
    if (!file.seek(fileSize - searchLen)) {
        if (error) *error = QStringLiteral("无法定位 ZIP 目录。");
        return false;
    }
    const QByteArray tail = file.read(searchLen);
    qint64 eocdRel = -1;
    for (qint64 i = tail.size() - 22; i >= 0; --i) {
        const auto* p = reinterpret_cast<const uint8_t*>(tail.constData() + i);
        if (readLe32(p) == 0x06054B50u) {
            const uint16_t commentLen = readLe16(p + 20);
            if (i + 22 + commentLen == tail.size()) {
                eocdRel = i;
                break;
            }
        }
    }
    if (eocdRel < 0) {
        if (error) *error = QStringLiteral("未找到有效的 ZIP 结束标记。");
        return false;
    }

    const auto* eocd = reinterpret_cast<const uint8_t*>(tail.constData() + eocdRel);
    uint64_t entryCount = readLe16(eocd + 10);
    uint64_t cdSize = readLe32(eocd + 12);
    uint64_t cdOffset = readLe32(eocd + 16);

    // Handle ZIP64 EOCD if sentinel values are present.
    const qint64 eocdAbs = (fileSize - searchLen) + eocdRel;
    if ((entryCount == 0xFFFFu || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) && eocdAbs >= 20) {
        if (file.seek(eocdAbs - 20)) {
            uint8_t loc[20]{};
            if (file.read(reinterpret_cast<char*>(loc), 20) == 20 && readLe32(loc) == 0x07064B50u) {
                const uint64_t z64Offset = readLe64(loc + 8);
                if (z64Offset <= uint64_t(fileSize) && file.seek(qint64(z64Offset))) {
                    uint8_t z64[56]{};
                    if (file.read(reinterpret_cast<char*>(z64), 56) == 56 && readLe32(z64) == 0x06064B50u) {
                        entryCount = readLe64(z64 + 32);
                        cdSize = readLe64(z64 + 40);
                        cdOffset = readLe64(z64 + 48);
                    }
                }
            }
        }
    }

    if (entryCount > uint64_t(maxEntries)) {
        if (error) *error = QStringLiteral("ZIP 条目数量超过安全上限。");
        return false;
    }
    if (cdOffset > uint64_t(fileSize) || cdSize > uint64_t(fileSize) - cdOffset || cdSize > 64ULL * 1024 * 1024) {
        if (error) *error = QStringLiteral("ZIP 中央目录边界非法。");
        return false;
    }
    if (!file.seek(qint64(cdOffset))) {
        if (error) *error = QStringLiteral("无法读取 ZIP 中央目录。");
        return false;
    }
    const QByteArray cd = file.read(qint64(cdSize));
    if (uint64_t(cd.size()) != cdSize) {
        if (error) *error = QStringLiteral("ZIP 中央目录截断。");
        return false;
    }

    entries.clear();
    entries.reserve(size_t(entryCount));
    size_t pos = 0;
    for (uint64_t i = 0; i < entryCount; ++i) {
        if (pos + 46 > size_t(cd.size())) {
            if (error) *error = QStringLiteral("ZIP 条目头截断。");
            return false;
        }
        const auto* h = reinterpret_cast<const uint8_t*>(cd.constData() + pos);
        if (readLe32(h) != 0x02014B50u) {
            if (error) *error = QStringLiteral("ZIP 中央目录签名无效。");
            return false;
        }
        const uint16_t versionMadeBy = readLe16(h + 4);
        const uint16_t flags = readLe16(h + 8);
        const uint16_t method = readLe16(h + 10);
        const uint32_t crc32 = readLe32(h + 16);
        uint64_t compSize = readLe32(h + 20);
        uint64_t uncompSize = readLe32(h + 24);
        const uint16_t nameLen = readLe16(h + 28);
        const uint16_t extraLen = readLe16(h + 30);
        const uint16_t commentLen = readLe16(h + 32);
        const uint32_t extAttrs = readLe32(h + 38);
        uint64_t localOffset = readLe32(h + 42);
        if (pos + 46 + nameLen + extraLen + commentLen > size_t(cd.size())) {
            if (error) *error = QStringLiteral("ZIP 条目扩展数据截断。");
            return false;
        }
        if (flags & 0x0001u) {
            if (error) *error = QStringLiteral("不支持加密的 ZIP 压缩包。");
            return false;
        }

        // Parse ZIP64 extra field if needed.
        size_t exPos = pos + 46 + nameLen;
        const size_t exEnd = exPos + extraLen;
        while (exPos + 4 <= exEnd) {
            const auto* ep = reinterpret_cast<const uint8_t*>(cd.constData() + exPos);
            const uint16_t tag = readLe16(ep);
            const uint16_t sz = readLe16(ep + 2);
            exPos += 4;
            if (exPos + sz > exEnd) break;
            if (tag == 0x0001u) {
                size_t p = exPos;
                if (uncompSize == 0xFFFFFFFFu && p + 8 <= exPos + sz) {
                    uncompSize = readLe64(reinterpret_cast<const uint8_t*>(cd.constData() + p));
                    p += 8;
                }
                if (compSize == 0xFFFFFFFFu && p + 8 <= exPos + sz) {
                    compSize = readLe64(reinterpret_cast<const uint8_t*>(cd.constData() + p));
                    p += 8;
                }
                if (localOffset == 0xFFFFFFFFu && p + 8 <= exPos + sz) {
                    localOffset = readLe64(reinterpret_cast<const uint8_t*>(cd.constData() + p));
                }
                break;
            }
            exPos += sz;
        }

        const QString name = QString::fromUtf8(cd.constData() + pos + 46, nameLen);
        const bool unixAttrs = (versionMadeBy >> 8) == 3;
        const uint32_t unixMode = (extAttrs >> 16) & 0170000u;
        const bool isSymlink = unixAttrs && unixMode == 0120000u;
        const bool isDir = name.endsWith(u'/') || name.endsWith(u'\\') || (unixAttrs && unixMode == 0040000u);

        entries.push_back({name, method, crc32, compSize, uncompSize, localOffset, isDir, isSymlink});
        pos += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool extractZipEntryToFile(QFile& zipFile, const ZipEntry& entry, const QString& targetPath,
                           qint64& extractedBytes, const ExtractOptions& options, QString* error)
{
    if (entry.method != 0 && entry.method != 8) {
        if (error) *error = QStringLiteral("不支持的 ZIP 压缩方式（%1）。").arg(entry.method);
        return false;
    }
    if (options.maxTotalBytes > 0
        && (entry.uncompressedSize > uint64_t(options.maxTotalBytes)
            || extractedBytes + qint64(entry.uncompressedSize) > options.maxTotalBytes)) {
        if (error) *error = QStringLiteral("解压内容超过安全大小上限。");
        return false;
    }
    if (entry.localHeaderOffset + 30 > uint64_t(zipFile.size()) || !zipFile.seek(qint64(entry.localHeaderOffset))) {
        if (error) *error = QStringLiteral("ZIP 本地头偏移无效。");
        return false;
    }
    uint8_t lh[30]{};
    if (zipFile.read(reinterpret_cast<char*>(lh), 30) != 30 || readLe32(lh) != 0x04034B50u) {
        if (error) *error = QStringLiteral("ZIP 本地文件头损坏。");
        return false;
    }
    const uint16_t nameLen = readLe16(lh + 26);
    const uint16_t extraLen = readLe16(lh + 28);
    const uint64_t dataOffset = entry.localHeaderOffset + 30 + nameLen + extraLen;
    if (dataOffset > uint64_t(zipFile.size())
        || entry.compressedSize > uint64_t(zipFile.size()) - dataOffset
        || !zipFile.seek(qint64(dataOffset))) {
        if (error) *error = QStringLiteral("ZIP 条目数据区间无效。");
        return false;
    }

    return writeNewFileChecked(
        targetPath,
        [&](QIODevice& out) {
            uint32_t crc = 0;
            uint64_t written = 0;
            auto consume = [&](const uint8_t* data, size_t len) {
                if (isCancelled(options)) {
                    if (error) *error = QStringLiteral("已取消解压。");
                    return false;
                }
                written += len;
                extractedBytes += qint64(len);
                if (written > entry.uncompressedSize
                    || (options.maxTotalBytes > 0 && extractedBytes > options.maxTotalBytes)) {
                    if (error) *error = QStringLiteral("ZIP 条目解压大小异常（可能为压缩炸弹）。");
                    return false;
                }
                if (out.write(reinterpret_cast<const char*>(data), qint64(len)) != qint64(len)) {
                    if (error) *error = QStringLiteral("写入解压文件失败，请检查磁盘空间。");
                    return false;
                }
                crc = updateCrc32(crc, data, len);
                return true;
            };

            if (entry.method == 0) {
                if (entry.compressedSize != entry.uncompressedSize) {
                    if (error) *error = QStringLiteral("ZIP 存储条目大小不一致。");
                    return false;
                }
                std::array<uint8_t, 16384> buf{};
                uint64_t remaining = entry.compressedSize;
                while (remaining > 0) {
                    const qint64 chunk = qint64(std::min<uint64_t>(remaining, buf.size()));
                    const qint64 got = zipFile.read(reinterpret_cast<char*>(buf.data()), chunk);
                    if (got != chunk) {
                        if (error) *error = QStringLiteral("ZIP 数据读取截断。");
                        return false;
                    }
                    if (!consume(buf.data(), size_t(got))) return false;
                    remaining -= uint64_t(got);
                }
            } else {
                BitReader reader(zipFile, qint64(entry.compressedSize));
                if (!inflateStream(reader, consume, options, error)) return false;
            }

            if (written != entry.uncompressedSize || crc != entry.crc32) {
                if (error) *error = QStringLiteral("ZIP 文件校验失败（CRC 不匹配）。");
                return false;
            }
            return true;
        },
        error);
}

} // namespace

bool extractZip(const QString& archivePath, const QString& destDir, const ExtractOptions& options, QString* error)
{
    if (!QDir().mkpath(destDir)) {
        if (error) *error = QStringLiteral("无法创建解压目录。");
        return false;
    }
    QFile file(archivePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法打开 ZIP 文件：%1").arg(file.errorString());
        return false;
    }
    std::vector<ZipEntry> entries;
    if (!readZipCentralDirectory(file, entries, options.maxEntries, error)) return false;

    qint64 extractedBytes = 0;
    for (const auto& entry : entries) {
        if (isCancelled(options)) {
            if (error) *error = QStringLiteral("已取消解压。");
            return false;
        }
        if (entry.isSymlink) continue;
        QString targetPath;
        if (!resolveSafeTarget(destDir, entry.name, &targetPath, error)) return false;
        if (entry.isDirectory) {
            if (!QDir().mkpath(targetPath)) {
                if (error) *error = QStringLiteral("无法创建目录：%1").arg(targetPath);
                return false;
            }
            continue;
        }
        if (!extractZipEntryToFile(file, entry, targetPath, extractedBytes, options, error)) return false;
    }
    return true;
}

bool extractZipPrefixFlat(const QString& archivePath, const QString& entryGlob, const QString& destDir,
                          const ExtractOptions& options, QString* error)
{
    if (!QDir().mkpath(destDir)) {
        if (error) *error = QStringLiteral("无法创建解压目录。");
        return false;
    }
    QFile file(archivePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法打开 ZIP 文件：%1").arg(file.errorString());
        return false;
    }
    std::vector<ZipEntry> entries;
    if (!readZipCentralDirectory(file, entries, options.maxEntries, error)) return false;

    qint64 extractedBytes = 0;
    for (const auto& entry : entries) {
        if (isCancelled(options)) {
            if (error) *error = QStringLiteral("已取消解压。");
            return false;
        }
        if (entry.isDirectory || entry.isSymlink) continue;
        QString cleanRel;
        if (!sanitizeRelativePath(entry.name, &cleanRel)) {
            if (error) *error = QStringLiteral("压缩包包含不安全路径：%1").arg(entry.name.left(120));
            return false;
        }
        if (!matchSimpleGlob(entryGlob, cleanRel)) continue;
        const QString baseName = QFileInfo(cleanRel).fileName();
        QString targetPath;
        if (!resolveSafeTarget(destDir, baseName, &targetPath, error)) return false;
        if (!extractZipEntryToFile(file, entry, targetPath, extractedBytes, options, error)) return false;
    }
    return true;
}

} // namespace SafeArchive
