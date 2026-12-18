#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

class QIODevice;

// zlib's deflate, a piece at a time: gzip files for SQL exports, and the raw
// streams inside an .xlsx (a zip).
namespace rowan::compress {

class Deflater {
public:
    enum class Kind { Gzip, Raw };
    Deflater(QIODevice* out, Kind kind);
    ~Deflater();
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;

    bool write(const QByteArray& bytes, QString* error);
    bool finish(QString* error);  // flushes the end of the stream
    quint32 crc() const { return crc_; }
    quint64 bytesIn() const { return in_; }
    quint64 bytesOut() const { return out_; }

private:
    bool pump(int flush, QString* error);
    struct Impl;
    std::unique_ptr<Impl> impl_;
    QIODevice* device_;
    quint32 crc_ = 0;
    quint64 in_ = 0;
    quint64 out_ = 0;
};

quint32 crc32(quint32 crc, const QByteArray& bytes);

}  // namespace rowan::compress
