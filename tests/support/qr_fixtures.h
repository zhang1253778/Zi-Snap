#pragma once

#include <QImage>
#include <QPainter>

#include <array>

namespace QrFixtures {

// Real QR module matrices generated with Core Image, stored left to right from the low bit.
inline const auto webText = QStringLiteral("https://example.com/qr");
inline constexpr std::array<quint32, 27> web{
    0x00000000, 0x03fa40fe, 0x020be082, 0x02e88aba, 0x02e9faba, 0x02ea5aba,
    0x0209a682, 0x03faaafe, 0x00029600, 0x00f868fa, 0x01146d3a, 0x0353d480,
    0x021b8f14, 0x03addbf2, 0x0152af42, 0x037900ba, 0x023fa21a, 0x00bee4ea,
    0x00638a00, 0x03aa74fe, 0x00621a82, 0x03bf1eba, 0x03ed6aba, 0x02c1caba,
    0x02766482, 0x03fcaafe, 0x00000000,
};

inline const auto chineseText = QStringLiteral("紫色截图 · 二维码");
inline constexpr std::array<quint32, 27> chinese{
    0x00000000, 0x03fb6cfe, 0x02083a82, 0x02e8c0ba, 0x02e944ba, 0x02e9eeba,
    0x0208e082, 0x03faaafe, 0x00011c00, 0x012244aa, 0x03ec6b34, 0x004c76d2,
    0x01b2a476, 0x0300e8c6, 0x02f0b614, 0x00a3fdea, 0x02f8a53c, 0x03befac2,
    0x03e3d200, 0x01ea04fe, 0x00e21482, 0x007f6aba, 0x005d54ba, 0x02067eba,
    0x01bb9082, 0x0332eafe, 0x00000000,
};

inline const auto fileUrlText = QStringLiteral("file:///tmp/qr");
inline constexpr std::array<quint32, 23> fileUrl{
    0x00000000, 0x003f88fe, 0x00208882, 0x002eb6ba, 0x002e8eba, 0x002eaaba,
    0x0020a682, 0x003faafe, 0x00000a00, 0x000fa0fa, 0x0023d12c, 0x001df7c4,
    0x002e7508, 0x0012ede6, 0x00275e00, 0x001938fe, 0x002e5a82, 0x003292ba,
    0x000fcaba, 0x000d6eba, 0x000b6882, 0x0017e6fe, 0x00000000,
};

inline const auto credentialsUrlText = QStringLiteral("https://example.com@evil.test/");
inline constexpr std::array<quint32, 31> credentialsUrl{
    0x00000000, 0x3fbdf2fe, 0x20a67282, 0x2eaa08ba, 0x2ea5b6ba, 0x2e92a8ba,
    0x20bb5082, 0x3faaaafe, 0x00070200, 0x349571da, 0x23bdcb7a, 0x182a58c2,
    0x23922a58, 0x0c05b7e0, 0x388ead72, 0x397b4298, 0x126a9a0e, 0x177bbac2,
    0x1d22a458, 0x0a23d4ba, 0x0b5cde68, 0x0feee3c4, 0x3e232600, 0x16b1a6fe,
    0x0629de82, 0x2be414ba, 0x161c26ba, 0x2918b2ba, 0x17aa9082, 0x10b11efe,
    0x00000000,
};

template <std::size_t Size>
void draw(QImage& image, QPoint origin, const std::array<quint32, Size>& modules, int cell = 4)
{
    QPainter painter(&image);
    painter.fillRect(QRect(origin, QSize(int(Size) * cell, int(Size) * cell)), Qt::white);
    for (int y = 0; y < int(Size); ++y) {
        for (int x = 0; x < int(Size); ++x) {
            if (modules[y] & (quint32(1) << x)) {
                painter.fillRect(origin.x() + x * cell, origin.y() + y * cell, cell, cell, Qt::black);
            }
        }
    }
}

} // namespace QrFixtures
