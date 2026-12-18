#include "tools/Encoding.h"

#include <QCoreApplication>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <icu.h>
#endif

namespace rowan::encoding {

namespace {

constexpr int kDetectBytes = 64 * 1024;
const QString kFallback = QStringLiteral("windows-1252");

QString tr(const char* text) { return QCoreApplication::translate("Encoding", text); }

// The usual list, by script, as name and label.
const QList<Choice>& candidates() {
    static const QList<Choice> list{
        {QStringLiteral("UTF-8"), QStringLiteral("Unicode (UTF-8)")},
        {QStringLiteral("UTF-16LE"), QStringLiteral("Unicode (UTF-16 little-endian)")},
        {QStringLiteral("UTF-16BE"), QStringLiteral("Unicode (UTF-16 big-endian)")},
        {QStringLiteral("UTF-32LE"), QStringLiteral("Unicode (UTF-32 little-endian)")},
        {QStringLiteral("UTF-32BE"), QStringLiteral("Unicode (UTF-32 big-endian)")},
        {QStringLiteral("windows-1252"), QStringLiteral("Western (Windows-1252)")},
        {QStringLiteral("ISO-8859-1"), QStringLiteral("Western (ISO Latin 1)")},
        {QStringLiteral("ISO-8859-15"), QStringLiteral("Western (ISO Latin 9)")},
        {QStringLiteral("macintosh"), QStringLiteral("Western (Mac OS Roman)")},
        {QStringLiteral("IBM437"), QStringLiteral("Western (DOS 437)")},
        {QStringLiteral("IBM850"), QStringLiteral("Western (DOS Latin 1)")},
        {QStringLiteral("windows-1250"), QStringLiteral("Central European (Windows-1250)")},
        {QStringLiteral("ISO-8859-2"), QStringLiteral("Central European (ISO Latin 2)")},
        {QStringLiteral("windows-1251"), QStringLiteral("Cyrillic (Windows-1251)")},
        {QStringLiteral("KOI8-R"), QStringLiteral("Cyrillic (KOI8-R)")},
        {QStringLiteral("KOI8-U"), QStringLiteral("Cyrillic (KOI8-U)")},
        {QStringLiteral("ISO-8859-5"), QStringLiteral("Cyrillic (ISO 8859-5)")},
        {QStringLiteral("windows-1253"), QStringLiteral("Greek (Windows-1253)")},
        {QStringLiteral("ISO-8859-7"), QStringLiteral("Greek (ISO 8859-7)")},
        {QStringLiteral("windows-1254"), QStringLiteral("Turkish (Windows-1254)")},
        {QStringLiteral("ISO-8859-9"), QStringLiteral("Turkish (ISO Latin 5)")},
        {QStringLiteral("windows-1255"), QStringLiteral("Hebrew (Windows-1255)")},
        {QStringLiteral("ISO-8859-8"), QStringLiteral("Hebrew (ISO 8859-8)")},
        {QStringLiteral("windows-1256"), QStringLiteral("Arabic (Windows-1256)")},
        {QStringLiteral("ISO-8859-6"), QStringLiteral("Arabic (ISO 8859-6)")},
        {QStringLiteral("windows-1257"), QStringLiteral("Baltic (Windows-1257)")},
        {QStringLiteral("ISO-8859-4"), QStringLiteral("Baltic (ISO Latin 4)")},
        {QStringLiteral("windows-1258"), QStringLiteral("Vietnamese (Windows-1258)")},
        {QStringLiteral("windows-874"), QStringLiteral("Thai (Windows-874)")},
        {QStringLiteral("Shift_JIS"), QStringLiteral("Japanese (Shift JIS)")},
        {QStringLiteral("EUC-JP"), QStringLiteral("Japanese (EUC)")},
        {QStringLiteral("ISO-2022-JP"), QStringLiteral("Japanese (ISO 2022-JP)")},
        {QStringLiteral("GB18030"), QStringLiteral("Chinese Simplified (GB 18030)")},
        {QStringLiteral("GBK"), QStringLiteral("Chinese Simplified (GBK)")},
        {QStringLiteral("Big5"), QStringLiteral("Chinese Traditional (Big 5)")},
        {QStringLiteral("Big5-HKSCS"), QStringLiteral("Chinese Traditional (Big 5 HKSCS)")},
        {QStringLiteral("EUC-KR"), QStringLiteral("Korean (EUC)")},
        {QStringLiteral("ISO-2022-KR"), QStringLiteral("Korean (ISO 2022-KR)")},
    };
    return list;
}

#ifdef Q_OS_WIN
bool available(const QString& name) {
    UErrorCode status = U_ZERO_ERROR;
    UConverter* c = ucnv_open(name.toUtf8().constData(), &status);
    if (c) ucnv_close(c);
    return U_SUCCESS(status) && c;
}
#else
bool available(const QString& name) {
    return QStringDecoder(name.toUtf8().constData()).isValid();
}
#endif


}  // namespace

QList<Choice> common() {
    static const QList<Choice> list = [] {
        QList<Choice> out;
        for (const Choice& c : candidates())
            if (available(c.name)) out.append(c);
        return out;
    }();
    return list;
}

QStringList all() {
#ifdef Q_OS_WIN
    static const QStringList list = [] {
        QSet<QString> seen;
        for (const Choice& c : common()) seen.insert(c.name.toLower());
        QStringList out;
        const int32_t count = ucnv_countAvailable();
        for (int32_t i = 0; i < count; ++i) {
            const char* name = ucnv_getAvailableName(i);
            UErrorCode status = U_ZERO_ERROR;
            const char* standard = ucnv_getStandardName(name, "IANA", &status);
            if (!standard || U_FAILURE(status)) {
                status = U_ZERO_ERROR;
                standard = ucnv_getStandardName(name, "MIME", &status);
            }
            const QString shown = QString::fromLatin1(standard && U_SUCCESS(status) ? standard : name);
            if (seen.contains(shown.toLower())) continue;
            seen.insert(shown.toLower());
            out.append(shown);
        }
        std::sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
        return out;
    }();
    return list;
#else
    return {};
#endif
}

bool isUtf8(const QString& name) {
    return name.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0 || name.compare(QLatin1String("utf8"), Qt::CaseInsensitive) == 0;
}

QString labelFor(const QString& name) {
    for (const Choice& c : candidates())
        if (c.name.compare(name, Qt::CaseInsensitive) == 0) return c.label;
    return name;
}

namespace {

unsigned ansiOverride = 0;

// A Windows code page number's converter name; empty for one Rowan doesn't map.
QString pageName(unsigned page) {
    switch (page) {
    case 65001: return QStringLiteral("UTF-8");
    case 932: return QStringLiteral("Shift_JIS");
    case 936: return QStringLiteral("GBK");
    case 949: return QStringLiteral("windows-949");
    case 950: return QStringLiteral("Big5");
    case 874: return QStringLiteral("windows-874");
    default: break;
    }
    if (page >= 1250 && page <= 1258) return QStringLiteral("windows-%1").arg(page);
    return {};
}

}  // namespace

void setAnsiCodePageForTests(unsigned page) { ansiOverride = page; }

QString systemCodePage() {
    unsigned page = ansiOverride;
#ifdef Q_OS_WIN
    if (!page) page = GetACP();
#endif
    const QString name = pageName(page);
    return name.isEmpty() ? kFallback : name;
}

QString legacyCodePage() {
#ifdef Q_OS_WIN
    // The user's locale's ANSI page, which stays 1252 (say) even when GetACP says UTF-8.
    DWORD page = 0;
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                        reinterpret_cast<LPWSTR>(&page), sizeof(page) / sizeof(wchar_t))) {
        const QString name = pageName(page);
        if (!name.isEmpty() && !isUtf8(name)) return name;
    }
#endif
    return kFallback;
}

namespace {

// Whether the sample reads cleanly as name; a character cut off at its end is
// fine when more of the file follows.
// Control characters other than tabs and line breaks mean the bytes weren't
// text in that encoding: Windows-1252, say, reading its five unused bytes.
bool decodesCleanly(const QByteArray& sample, const QString& name, bool whole) {
    Decoder decoder;
    QString out, error;
    if (!decoder.open(name, &error) || !decoder.decode(sample, out, whole, &error)) return false;
    return std::none_of(out.cbegin(), out.cend(), [](QChar c) {
        const char16_t u = c.unicode();
        return (u < 0x20 && u != 0x09 && u != 0x0A && u != 0x0D && u != 0x0C) || (u >= 0x7F && u <= 0x9F);  // tab, line feed, return, form feed
    });
}

bool multiByte(const QString& name) {
    static const QStringList cjk{"Shift_JIS", "EUC-JP", "ISO-2022-JP", "GB18030", "Big5", "EUC-KR", "ISO-2022-KR", "ISO-2022-CN"};
    return cjk.contains(name);
}

}  // namespace

QString detect(const QByteArray& head, bool whole) {
    const QByteArray sample = head.left(kDetectBytes);
    whole = whole && head.size() <= kDetectBytes;
    // A UTF-8 mark wins, unless what follows it isn't UTF-8: then the rest decides.
    if (sample.startsWith("\xEF\xBB\xBF"))
        return decodesCleanly(sample, QStringLiteral("UTF-8"), whole) ? QStringLiteral("UTF-8") : detect(head.mid(3), whole);
    if (sample.startsWith(QByteArray("\xFF\xFE\x00\x00", 4))) return QStringLiteral("UTF-32LE");
    if (sample.startsWith(QByteArray("\x00\x00\xFE\xFF", 4))) return QStringLiteral("UTF-32BE");
    if (sample.startsWith("\xFF\xFE")) return QStringLiteral("UTF-16LE");
    if (sample.startsWith("\xFE\xFF")) return QStringLiteral("UTF-16BE");
    if (decodesCleanly(sample, QStringLiteral("UTF-8"), whole)) return QStringLiteral("UTF-8");
#ifdef Q_OS_WIN
    // ICU's guesses, most confident first; the first that reads the sample
    // cleanly wins. Its UTF-16 guesses without a mark and its EBCDIC ones don't
    // fit text files, which have line breaks and ASCII.
    constexpr int32_t kMinConfidence = 10;
    const bool nuls = sample.contains('\0');
    UErrorCode status = U_ZERO_ERROR;
    UCharsetDetector* detector = ucsdet_open(&status);
    QString found;
    constexpr int32_t kSure = 50;
    int32_t foundConfidence = 0;
    if (U_SUCCESS(status)) {
        ucsdet_setText(detector, sample.constData(), int32_t(sample.size()), &status);
        int32_t count = 0;
        const UCharsetMatch** matches = U_SUCCESS(status) ? ucsdet_detectAll(detector, &count, &status) : nullptr;
        for (int32_t i = 0; matches && U_SUCCESS(status) && i < count; ++i) {
            UErrorCode s = U_ZERO_ERROR;
            QString name = QString::fromLatin1(ucsdet_getName(matches[i], &s));
            const int32_t confidence = ucsdet_getConfidence(matches[i], &s);
            if (U_FAILURE(s) || confidence < kMinConfidence) break;
            if (name.startsWith(QLatin1String("IBM42"))) continue;
            if (name.startsWith(QLatin1String("UTF-16")) || name.startsWith(QLatin1String("UTF-32"))) {
                if (!nuls) continue;
            }
            // ICU says ISO-8859-1 for text that's really Windows-1252, a superset of it.
            if (name == u"ISO-8859-1") name = kFallback;
            if (!available(name) || !decodesCleanly(sample, name, whole)) continue;
            // The most confident clean guess, except that a clean multi-byte one beats
            // an unsure single-byte one: Western text rarely forms valid CJK sequences.
            if (found.isEmpty()) {
                found = name;
                foundConfidence = confidence;
            } else if (!multiByte(found) && foundConfidence < kSure && multiByte(name)) {
                found = name;
                break;
            }
            if (multiByte(found) || foundConfidence >= kSure) break;
        }
        ucsdet_close(detector);
    }
    // A handful of accented letters can't tell one single-byte page from another,
    // so with that little to go on the locale's page wins if it reads cleanly too.
    constexpr qsizetype kFewHighBytes = 16;
    const auto highBytes = std::count_if(sample.cbegin(), sample.cend(), [](char c) { return uchar(c) >= 0x80; });
    if (!found.isEmpty() && !multiByte(found) && highBytes < kFewHighBytes) {
        const QString legacy = legacyCodePage();
        if (legacy != found && decodesCleanly(sample, legacy, whole)) return legacy;
    }
    if (!found.isEmpty()) return found;
#endif
    // Unsure: what Notepad and Excel assume, the locale's 8-bit code page. Not GetACP,
    // which is UTF-8 with Windows' "Use Unicode UTF-8" option on, and these bytes aren't.
    const QString legacy = legacyCodePage();
    return decodesCleanly(sample, legacy, whole) ? legacy : kFallback;
}

// --- Decoder ----------------------------------------------------------------

#ifdef Q_OS_WIN
struct Decoder::Impl {
    UConverter* converter = nullptr;
    QString name;
    ~Impl() {
        if (converter) ucnv_close(converter);
    }
};
#else
struct Decoder::Impl {
    QStringDecoder decoder;
    QString name;
};
#endif

Decoder::Decoder() : impl_(std::make_unique<Impl>()) {}
Decoder::~Decoder() = default;

bool Decoder::open(const QString& name, QString* error) {
    impl_ = std::make_unique<Impl>();
    impl_->name = name;
    offset_ = 0;
    started_ = false;
#ifdef Q_OS_WIN
    UErrorCode status = U_ZERO_ERROR;
    impl_->converter = ucnv_open(name.toUtf8().constData(), &status);
    if (U_FAILURE(status) || !impl_->converter) {
        if (error) *error = tr("%1 isn't an encoding Rowan can read.").arg(name);
        return false;
    }
    // Stop at the first byte that doesn't belong, rather than put in a replacement.
    status = U_ZERO_ERROR;
    ucnv_setToUCallBack(impl_->converter, UCNV_TO_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &status);
    return true;
#else
    impl_->decoder = QStringDecoder(name.toUtf8().constData());
    if (!impl_->decoder.isValid()) {
        if (error) *error = tr("%1 isn't an encoding Rowan can read.").arg(name);
        return false;
    }
    return true;
#endif
}

bool Decoder::decode(const QByteArray& bytes, QString& out, bool last, QString* error) {
    out.clear();
    // A UTF-8 byte-order mark on a file read as something else is still a mark, not text.
    if (offset_ == 0 && !impl_->name.startsWith(QLatin1String("UTF"), Qt::CaseInsensitive) && bytes.startsWith("\xEF\xBB\xBF")) {
        offset_ = 3;
        return decode(bytes.mid(3), out, last, error);
    }
#ifdef Q_OS_WIN
    if (!impl_->converter) return false;
    // UTF-16 is at most one unit a byte, plus what was held from the last piece.
    std::vector<UChar> buffer(size_t(bytes.size()) + 8);
    const char* source = bytes.constData();
    const char* sourceEnd = source + bytes.size();
    while (true) {
        UChar* target = buffer.data();
        UErrorCode status = U_ZERO_ERROR;
        ucnv_toUnicode(impl_->converter, &target, buffer.data() + buffer.size(), &source, sourceEnd, nullptr, last, &status);
        out += QStringView(reinterpret_cast<const char16_t*>(buffer.data()), target - buffer.data());
        if (status == U_BUFFER_OVERFLOW_ERROR) continue;
        if (U_FAILURE(status)) {
            char bad[8] = {};
            int8_t length = sizeof(bad);
            UErrorCode ignored = U_ZERO_ERROR;
            ucnv_getInvalidChars(impl_->converter, bad, &length, &ignored);
            const qint64 at = offset_ + (source - bytes.constData()) - length;
            if (error)
                *error = status == U_TRUNCATED_CHAR_FOUND
                             ? tr("The file ends partway through a character, so it isn't %1. Try another encoding.").arg(labelFor(impl_->name))
                             : (guessed_ ? tr("Byte %1 (0x%2) isn't valid %3, though the start of the file read as it. "
                                              "Pick the file's encoding from the menu.")
                                         : tr("Byte %1 (0x%2) isn't valid %3. Try another encoding, or Auto-detect."))
                                   .arg(at + 1)
                                   .arg(QString::fromLatin1(QByteArray(bad, std::max<int>(length, 1)).toHex(' ').toUpper()))
                                   .arg(labelFor(impl_->name));
            return false;
        }
        break;
    }
#else
    out = impl_->decoder.decode(bytes);
    if (last) out += impl_->decoder.decode(QByteArray());
    if (impl_->decoder.hasError()) {
        if (error) *error = tr("The file isn't valid %1. Try another encoding.").arg(labelFor(impl_->name));
        return false;
    }
#endif
    offset_ += bytes.size();
    // A byte-order mark marks the encoding; it isn't text.
    if (!started_ && !out.isEmpty()) {
        if (out.front() == QChar(0xFEFF)) out.remove(0, 1);
        started_ = true;
    }
    return true;
}

// --- Encoder ----------------------------------------------------------------

#ifdef Q_OS_WIN
struct Encoder::Impl {
    UConverter* converter = nullptr;
    QString name;
    ~Impl() {
        if (converter) ucnv_close(converter);
    }
};
#else
struct Encoder::Impl {
    QStringEncoder encoder;
    QString name;
};
#endif

Encoder::Encoder() : impl_(std::make_unique<Impl>()) {}
Encoder::~Encoder() = default;

bool Encoder::open(const QString& name, QString* error) {
    impl_ = std::make_unique<Impl>();
    impl_->name = name;
#ifdef Q_OS_WIN
    UErrorCode status = U_ZERO_ERROR;
    impl_->converter = ucnv_open(name.toUtf8().constData(), &status);
    if (U_FAILURE(status) || !impl_->converter) {
        if (error) *error = tr("%1 isn't an encoding Rowan can write.").arg(name);
        return false;
    }
    status = U_ZERO_ERROR;
    ucnv_setFromUCallBack(impl_->converter, UCNV_FROM_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &status);
    return true;
#else
    impl_->encoder = QStringEncoder(name.toUtf8().constData());
    if (!impl_->encoder.isValid()) {
        if (error) *error = tr("%1 isn't an encoding Rowan can write.").arg(name);
        return false;
    }
    return true;
#endif
}

bool Encoder::encode(const QString& text, QByteArray& out, QString* error) {
    out.clear();
#ifdef Q_OS_WIN
    if (!impl_->converter) return false;
    // A UTF-16 unit is at most four bytes in any encoding ICU has.
    constexpr qsizetype kWidest = 4;
    QByteArray buffer(text.size() * kWidest + 16, Qt::Uninitialized);
    const UChar* source = reinterpret_cast<const UChar*>(text.utf16());
    const UChar* sourceEnd = source + text.size();
    char* target = buffer.data();
    UErrorCode status = U_ZERO_ERROR;
    ucnv_fromUnicode(impl_->converter, &target, buffer.data() + buffer.size(), &source, sourceEnd, nullptr, false, &status);
    if (U_FAILURE(status)) {
        // The character it stopped on: just before where the source got to.
        const qsizetype at = std::max<qsizetype>(0, (source - reinterpret_cast<const UChar*>(text.utf16())) - 1);
        QString what = text.mid(at, text.at(at).isHighSurrogate() ? 2 : 1);
        if (at > 0 && text.at(at).isLowSurrogate()) what = text.mid(at - 1, 2);
        if (error) *error = tr("“%1” can't be written in %2. Pick an encoding that has it, like Unicode (UTF-8).").arg(what, labelFor(impl_->name));
        return false;
    }
    buffer.truncate(target - buffer.data());
    out = buffer;
    return true;
#else
    out = impl_->encoder.encode(text);
    if (impl_->encoder.hasError()) {
        if (error) *error = tr("Some characters can't be written in %1.").arg(labelFor(impl_->name));
        return false;
    }
    return true;
#endif
}

QByteArray Encoder::byteOrderMark() const {
    const QString n = impl_->name.toUpper();
    if (n == u"UTF-8") return QByteArray("\xEF\xBB\xBF");
    if (n == u"UTF-16LE") return QByteArray("\xFF\xFE");
    if (n == u"UTF-16BE") return QByteArray("\xFE\xFF");
    if (n == u"UTF-32LE") return QByteArray("\xFF\xFE\x00\x00", 4);
    if (n == u"UTF-32BE") return QByteArray("\x00\x00\xFE\xFF", 4);
    return {};
}

}  // namespace rowan::encoding
