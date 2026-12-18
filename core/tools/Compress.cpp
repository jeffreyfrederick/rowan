#include "tools/Compress.h"

#include <QCoreApplication>
#include <QIODevice>

#include <vector>

#include <zlib.h>

namespace rowan::compress {

namespace {

constexpr int kLevel = 6;          // zlib's default: the usual balance of size and speed
constexpr int kMemoryLevel = 8;    // zlib's default
constexpr int kWindowBits = 15;    // 32 KB window, the most deflate has
constexpr int kGzipHeader = 16;    // added to the window bits, asks for a gzip wrapper
constexpr size_t kChunk = 64 * 1024;

QString tr(const char* text) { return QCoreApplication::translate("Compress", text); }

}  // namespace

struct Deflater::Impl {
    z_stream stream{};
    bool ready = false;
    std::vector<unsigned char> buffer = std::vector<unsigned char>(kChunk);
    ~Impl() {
        if (ready) deflateEnd(&stream);
    }
};

Deflater::Deflater(QIODevice* out, Kind kind) : impl_(std::make_unique<Impl>()), device_(out) {
    // Negative window bits: raw deflate, the zip format's own.
    const int bits = kind == Kind::Gzip ? kWindowBits + kGzipHeader : -kWindowBits;
    impl_->ready = deflateInit2(&impl_->stream, kLevel, Z_DEFLATED, bits, kMemoryLevel, Z_DEFAULT_STRATEGY) == Z_OK;
    crc_ = quint32(::crc32(0L, Z_NULL, 0));
}

Deflater::~Deflater() = default;

bool Deflater::pump(int flush, QString* error) {
    z_stream& s = impl_->stream;
    do {
        s.next_out = impl_->buffer.data();
        s.avail_out = uInt(impl_->buffer.size());
        const int status = deflate(&s, flush);
        if (status == Z_STREAM_ERROR) {
            if (error) *error = tr("Compressing failed.");
            return false;
        }
        const qint64 made = qint64(impl_->buffer.size() - s.avail_out);
        if (made > 0 && device_->write(reinterpret_cast<const char*>(impl_->buffer.data()), made) != made) {
            if (error) *error = device_->errorString();
            return false;
        }
        out_ += quint64(made);
    } while (s.avail_out == 0);
    return true;
}

bool Deflater::write(const QByteArray& bytes, QString* error) {
    if (!impl_->ready) {
        if (error) *error = tr("Compressing couldn't start.");
        return false;
    }
    if (bytes.isEmpty()) return true;
    crc_ = compress::crc32(crc_, bytes);
    in_ += quint64(bytes.size());
    z_stream& s = impl_->stream;
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(bytes.constData()));
    s.avail_in = uInt(bytes.size());
    return pump(Z_NO_FLUSH, error);
}

bool Deflater::finish(QString* error) {
    if (!impl_->ready) {
        if (error) *error = tr("Compressing couldn't start.");
        return false;
    }
    impl_->stream.next_in = nullptr;
    impl_->stream.avail_in = 0;
    return pump(Z_FINISH, error);
}

quint32 crc32(quint32 crc, const QByteArray& bytes) {
    // zlib takes lengths as uInt; a QByteArray can be longer, so go in pieces.
    const char* data = bytes.constData();
    qsizetype left = bytes.size();
    uLong value = crc;
    while (left > 0) {
        const uInt n = uInt(std::min<qsizetype>(left, 1 << 30));
        value = ::crc32(value, reinterpret_cast<const Bytef*>(data), n);
        data += n;
        left -= n;
    }
    return quint32(value);
}

}  // namespace rowan::compress
