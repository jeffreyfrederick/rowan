#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>

// Text encodings for files Rowan reads: every one ICU knows on Windows (the copy
// built into Windows 10 and 11), the Unicode ones and Latin-1 elsewhere.
namespace rowan::encoding {

inline const QString kAuto = QStringLiteral("auto");

struct Choice {
    QString name;   // what a converter is opened with: "windows-1252"
    QString label;  // what the menu shows: "Western (Windows-1252)"
};
// The ones people mean, grouped by script, Unicode first.
QList<Choice> common();
// Every other name the converter knows, sorted, for the rest of the menu.
QStringList all();
// The encoding of a file's first bytes: a byte-order mark; else UTF-8 when they're
// valid UTF-8; else ICU's most confident guess that reads them cleanly; else the
// locale's 8-bit code page (legacyCodePage), as Notepad and Excel assume. whole: the
// sample is the whole file, so a character cut off at its end is wrong, not just cut.
QString detect(const QByteArray& sample, bool whole = true);
QString systemCodePage();  // GetACP's: UTF-8 with Windows' "Use Unicode UTF-8" option on
// Tests stand in for GetACP with a page, like 65001 for the UTF-8 option; 0 is the real one.
void setAnsiCodePageForTests(unsigned page);
// The 8-bit code page of the user's locale, never UTF-8: what a file that isn't
// valid UTF-8 was most likely written in.
QString legacyCodePage();
bool isUtf8(const QString& name);
// A name's menu label, or the name itself.
QString labelFor(const QString& name);

// Bytes to text, a piece at a time: a character split between pieces comes out
// whole. Bytes that aren't valid in the encoding stop it with an error, so a wrong
// pick never turns into quietly mangled data.
class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    bool open(const QString& name, QString* error);
    // last flushes a character cut short at the end. false with error on a bad byte;
    // offset is where in the whole input it was.
    bool decode(const QByteArray& bytes, QString& out, bool last, QString* error);
    // The encoding was Auto's guess from the file's start, so a bad byte later says
    // to pick one, not to try Auto again.
    void setGuessed(bool guessed) { guessed_ = guessed; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    qint64 offset_ = 0;
    bool started_ = false;
    bool guessed_ = false;
};

// Text to bytes, for exports. A character the encoding can't hold stops it with
// an error naming it, rather than writing a question mark in its place.
class Encoder {
public:
    Encoder();
    ~Encoder();
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    bool open(const QString& name, QString* error);
    bool encode(const QString& text, QByteArray& out, QString* error);
    // The mark that says what a file is, for encodings that have one.
    QByteArray byteOrderMark() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace rowan::encoding
