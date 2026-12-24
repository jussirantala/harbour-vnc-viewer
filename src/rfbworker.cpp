#include "rfbworker.h"
#include "rfbclient.h"
#include "des.h"

#include <QCoreApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QWaitCondition>
#include <QStringList>
#include <QVector>
#include <QtEndian>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <thread>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

const int kConnectTimeoutMs = 10000;
const int kMaxDimension = 16384;

enum Encoding : qint32 {
    EncRaw = 0,
    EncCopyRect = 1,
    EncHextile = 5,
    EncZlib = 6,
    EncTight = 7,
    EncZrle = 16,
    EncDesktopSize = -223,
    EncLastRect = -224,
};

// 32 bpp little-endian pixel (our negotiated format): bytes B, G, R, X
inline quint32 pixel32(const uchar *p) { return 0xff000000u | (p[2] << 16) | (p[1] << 8) | p[0]; }
// ZRLE compact pixel: the 3 least significant bytes of the pixel, little-endian: B, G, R
inline quint32 cpixel(const uchar *p) { return 0xff000000u | (p[2] << 16) | (p[1] << 8) | p[0]; }
// Tight compact pixel: R, G, B
inline quint32 tpixel(const uchar *p) { return 0xff000000u | (p[0] << 16) | (p[1] << 8) | p[2]; }

void putU16(QByteArray &b, quint16 v) { b.append(char(v >> 8)).append(char(v)); }
void putU32(QByteArray &b, quint32 v) { putU16(b, quint16(v >> 16)); putU16(b, quint16(v)); }

RfbError fail(const QString &msg, bool auth = false) { return RfbError{msg, auth}; }

// QImage reports a failed allocation as a null image, which must not be written to
// getaddrinfo() cannot be interrupted, so it runs on its own thread and the worker polls abort
// while it waits. An abandoned lookup frees its result when it finally returns.
struct Lookup
{
    QByteArray host;
    QByteArray port;
    QMutex mutex;
    QWaitCondition done;
    bool finished = false;
    bool abandoned = false;
    int rc = 0;
    addrinfo *res = nullptr;
};

QImage newImage(int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    if (img.isNull())
        throw std::bad_alloc();
    return img;
}

// bounds-checked reader over a decompressed buffer
struct Reader
{
    const uchar *p;
    int len;
    int pos = 0;
    Reader(const QByteArray &a) : p(reinterpret_cast<const uchar *>(a.constData())), len(a.size()) {}
    const uchar *take(int n)
    {
        if (n < 0 || pos + n > len)
            throw fail(QCoreApplication::translate("RfbWorker", "Truncated ZRLE data"));
        const uchar *r = p + pos;
        pos += n;
        return r;
    }
    quint8 u8() { return *take(1); }
    // a run never needs to be longer than a 64x64 tile; saturate so bad data cannot overflow
    int runLength()
    {
        int n = 1, b;
        do {
            b = u8();
            if (n <= 64 * 64)
                n += b;
        } while (b == 255);
        return n;
    }
};

} // namespace

RfbWorker::RfbWorker(RfbClient *client, const QString &host, int port, const QString &password)
    : m_client(client), m_host(host), m_port(port), m_password(password.toLatin1())
{
    m_inBuf.resize(65536);
    memset(&m_zlib, 0, sizeof m_zlib);
    memset(&m_zrle, 0, sizeof m_zrle);
    memset(m_tightZ, 0, sizeof m_tightZ);
    inflateInit(&m_zlib);
    inflateInit(&m_zrle);
    for (z_stream &z : m_tightZ)
        inflateInit(&z);
}

RfbWorker::~RfbWorker()
{
    inflateEnd(&m_zlib);
    inflateEnd(&m_zrle);
    for (z_stream &z : m_tightZ)
        inflateEnd(&z);
    m_password.fill(0);
}

QByteArray RfbWorker::encodingsMessage(int quality)
{
    QVector<qint32> enc;
    enc << EncTight << EncZrle << EncHextile << EncZlib << EncCopyRect << EncRaw
        << EncDesktopSize << EncLastRect
        << qint32(-32 + qBound(0, quality, 9))   // JPEG quality level (Tight)
        << qint32(-256 + 6);                     // compression level
    QByteArray m;
    m.append(char(2)).append(char(0));
    putU16(m, quint16(enc.size()));
    for (qint32 e : enc)
        putU32(m, quint32(e));
    return m;
}

void RfbWorker::run()
{
    bool connected = false;
    try {
        connectSocket();
        emit stateUpdate(RfbClient::Authenticating, QString(), false);
        handshake();
        serverInit();
        connected = true;
        emit stateUpdate(RfbClient::Connected, QString(), false);
        messageLoop();
    } catch (const RfbError &e) {
        if (!abort)
            emit stateUpdate(RfbClient::Error, e.message, e.authFailed);
    } catch (const std::bad_alloc &) {
        if (!abort)
            emit stateUpdate(RfbClient::Error, tr("Out of memory"), false);
    }
    {
        QMutexLocker lock(&m_client->m_sendMutex);
        m_client->m_fd = -1;
        if (m_fd >= 0)
            ::close(m_fd);
        m_fd = -1;
    }
    if (abort)
        emit stateUpdate(RfbClient::Disconnected, QString(), false);
    Q_UNUSED(connected)
}

// ---- socket ----

void RfbWorker::connectSocket()
{
    const std::shared_ptr<Lookup> lookup = std::make_shared<Lookup>();
    lookup->host = m_host.toUtf8();
    lookup->port = QByteArray::number(m_port);
    std::thread([lookup] {
        addrinfo hints;
        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *found = nullptr;
        const int result = getaddrinfo(lookup->host.constData(), lookup->port.constData(), &hints, &found);
        QMutexLocker lock(&lookup->mutex);
        if (lookup->abandoned) {
            if (result == 0)
                freeaddrinfo(found);
            return;
        }
        lookup->rc = result;
        lookup->res = found;
        lookup->finished = true;
        lookup->done.wakeAll();
    }).detach();
    int rc = 0;
    addrinfo *res = nullptr;
    {
        QMutexLocker lock(&lookup->mutex);
        while (!lookup->finished && !abort)
            lookup->done.wait(&lookup->mutex, 100);
        if (!lookup->finished) {
            lookup->abandoned = true;
            throw fail(tr("Cancelled"));
        }
        rc = lookup->rc;
        res = lookup->res;
    }
    if (rc != 0)
        throw fail(tr("Cannot resolve %1: %2").arg(m_host, QString::fromLocal8Bit(gai_strerror(rc))));

    QString lastError = tr("Connection failed");
    for (addrinfo *ai = res; ai && m_fd < 0 && !abort; ai = ai->ai_next) {
        const int fd = ::socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0)
            continue;
        const int flags = fcntl(fd, F_GETFL);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int err = 0;
        if (::connect(fd, ai->ai_addr, ai->ai_addrlen) < 0) {
            err = errno;
            if (err == EINPROGRESS) {
                err = ETIMEDOUT;
                for (int waited = 0; waited < kConnectTimeoutMs && !abort; waited += 250) {
                    pollfd pfd = {fd, POLLOUT, 0};
                    if (poll(&pfd, 1, 250) > 0) {
                        socklen_t len = sizeof err;
                        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
                        break;
                    }
                }
            }
        }
        if (err != 0 || abort) {
            lastError = abort ? tr("Cancelled") : QString::fromLocal8Bit(strerror(err));
            ::close(fd);
            continue;
        }
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
        // Detect a silently dead link (server asleep, Wi-Fi lost) in about 20 s
        // instead of hanging for hours: probe an idle connection every few
        // seconds and drop it when sent data stays unacknowledged.
        const int keepIdle = 10, keepIntvl = 5, keepCnt = 2;
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepIdle, sizeof keepIdle);
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepIntvl, sizeof keepIntvl);
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &keepCnt, sizeof keepCnt);
#ifdef TCP_USER_TIMEOUT
        const unsigned int userTimeoutMs = 20000;
        setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &userTimeoutMs, sizeof userTimeoutMs);
#endif
        m_fd = fd;
    }
    freeaddrinfo(res);
    if (m_fd < 0)
        throw fail(tr("Cannot connect to %1:%2: %3").arg(m_host).arg(m_port).arg(lastError));
    QMutexLocker lock(&m_client->m_sendMutex);
    m_client->m_fd = m_fd;
    if (abort)
        ::shutdown(m_fd, SHUT_RDWR);
}

void RfbWorker::readExact(void *dst, size_t n)
{
    char *out = static_cast<char *>(dst);
    while (n > 0) {
        if (m_inPos == m_inLen) {
            const ssize_t r = ::recv(m_fd, m_inBuf.data(), size_t(m_inBuf.size()), 0);
            if (r == 0 || abort)
                throw fail(tr("The server closed the connection"));
            if (r < 0) {
                if (errno == EINTR)
                    continue;
                throw fail(tr("Connection lost: %1").arg(QString::fromLocal8Bit(strerror(errno))));
            }
            m_inPos = 0;
            m_inLen = int(r);
        }
        const size_t chunk = qMin(n, size_t(m_inLen - m_inPos));
        memcpy(out, m_inBuf.constData() + m_inPos, chunk);
        m_inPos += int(chunk);
        out += chunk;
        n -= chunk;
    }
}

quint8 RfbWorker::u8() { quint8 v; readExact(&v, 1); return v; }
quint16 RfbWorker::u16() { uchar b[2]; readExact(b, 2); return qFromBigEndian<quint16>(b); }
quint32 RfbWorker::u32() { uchar b[4]; readExact(b, 4); return qFromBigEndian<quint32>(b); }
qint32 RfbWorker::s32() { return qint32(u32()); }

QByteArray RfbWorker::bytes(size_t n)
{
    if (n > 256u * 1024 * 1024)
        throw fail(tr("Invalid message length"));
    QByteArray b(int(n), Qt::Uninitialized);
    readExact(b.data(), n);
    return b;
}

void RfbWorker::skip(size_t n)
{
    char tmp[4096];
    while (n > 0) {
        const size_t c = qMin(n, sizeof tmp);
        readExact(tmp, c);
        n -= c;
    }
}

QString RfbWorker::reasonString()
{
    const quint32 len = u32();
    return QString::fromUtf8(bytes(qMin<quint32>(len, 65536)));
}

// ---- handshake ----

void RfbWorker::handshake()
{
    char ver[13] = {0};
    readExact(ver, 12);
    int major = 0, minor = 0;
    if (strncmp(ver, "RFB ", 4) != 0 || sscanf(ver + 4, "%3d.%3d", &major, &minor) != 2)
        throw fail(tr("Not a VNC server"));
    emit serverVersion(QStringLiteral("%1.%2").arg(major).arg(minor));
    m_minor = (major > 3 || minor >= 8) ? 8 : minor >= 7 ? 7 : 3;
    char reply[13];
    snprintf(reply, sizeof reply, "RFB 003.%03d\n", m_minor);
    m_client->send(QByteArray(reply, 12));

    int type = 0;
    if (m_minor == 3) {
        type = int(u32());
        if (type == 0)
            throw fail(tr("Server refused the connection: %1").arg(reasonString()));
        if (type != 1 && type != 2)
            throw fail(tr("Unsupported security type %1").arg(type));
    } else {
        const int n = u8();
        if (n == 0)
            throw fail(tr("Server refused the connection: %1").arg(reasonString()));
        const QByteArray types = bytes(n);
        QStringList offered;
        for (char t : types)
            offered << QString::number(uchar(t));
        // prefer no auth, then the classic VNC password, then the TightVNC wrapper
        for (int want : {1, 2, 16})
            if (types.contains(char(want))) {
                type = want;
                break;
            }
        if (!type)
            throw fail(tr("The server only offers unsupported security types (%1). If it is RealVNC "
                          "Server, set Encryption to \"Prefer off\" and Authentication to \"VNC password\".")
                       .arg(offered.join(QStringLiteral(", "))));
        m_client->send(QByteArray(1, char(type)));
    }

    bool needResult = true;
    if (type == 16) {
        tightSecurity();
    } else if (type == 2) {
        vncAuth();
    } else {
        needResult = m_minor >= 8; // RFB 3.3/3.7 send no result for "None"
    }

    if (needResult) {
        const quint32 result = u32();
        if (result != 0) {
            QString reason = m_minor >= 8 ? reasonString() : QString();
            if (reason.isEmpty())
                reason = result == 2 ? tr("Too many attempts, try again later") : tr("Wrong password");
            throw fail(reason, true);
        }
    }
}

void RfbWorker::tightSecurity()
{
    m_tight = true;
    const quint32 tunnels = u32();
    if (tunnels > 0) {
        skip(16 * tunnels);
        QByteArray none;
        putU32(none, 0); // NOTUNNEL
        m_client->send(none);
    }
    const quint32 authTypes = u32();
    if (authTypes == 0)
        return;
    quint32 chosen = 0;
    for (quint32 i = 0; i < authTypes; ++i) {
        const quint32 code = u32();
        skip(12); // vendor + name signature
        if ((code == 1 || code == 2) && (!chosen || code == 1))
            chosen = code;
    }
    if (!chosen)
        throw fail(tr("The server requires an unsupported login method"));
    QByteArray m;
    putU32(m, chosen);
    m_client->send(m);
    if (chosen == 2)
        vncAuth();
}

void RfbWorker::vncAuth()
{
    uint8_t challenge[16];
    readExact(challenge, 16);
    if (m_password.isEmpty())
        throw fail(tr("Password required"), true);
    vncEncryptChallenge(challenge, m_password.constData());
    m_client->send(QByteArray(reinterpret_cast<const char *>(challenge), 16));
}

void RfbWorker::serverInit()
{
    m_client->send(QByteArray(1, char(1))); // shared session: don't disconnect other viewers
    const int w = u16();
    const int h = u16();
    skip(16); // server pixel format; we set our own below
    const quint32 nameLength = u32();
    const QByteArray nameBytes = bytes(qMin<quint32>(nameLength, 4096));
    skip(nameLength - quint32(nameBytes.size())); // keep the stream in sync after a long name
    const QString name = QString::fromUtf8(nameBytes);
    if (m_tight) {
        const int serverMsgs = u16(), clientMsgs = u16(), encodings = u16();
        skip(2);
        skip(16 * size_t(serverMsgs + clientMsgs + encodings));
    }
    emit desktopName(name);
    resizeFramebuffer(w, h);

    // 32 bpp, depth 24, little endian, true colour, 8 bits per channel at 16/8/0 = QImage::Format_RGB32
    static const char pf[20] = {0, 0, 0, 0, 32, 24, 0, 1, 0, char(255), 0, char(255), 0, char(255), 16, 8, 0, 0, 0, 0};
    m_client->send(QByteArray(pf, 20));
    m_client->send(encodingsMessage(m_client->m_quality));
    requestUpdate(false);
}

void RfbWorker::resizeFramebuffer(int w, int h)
{
    if (w <= 0 || h <= 0 || w > kMaxDimension || h > kMaxDimension)
        throw fail(tr("Invalid screen size %1×%2").arg(w).arg(h));
    {
        QMutexLocker lock(&m_client->m_fbMutex);
        m_client->m_fb = newImage(w, h);
        m_client->m_fb.fill(Qt::black);
    }
    m_width = w;
    m_height = h;
    emit sizeChanged(w, h);
}

void RfbWorker::requestUpdate(bool incremental)
{
    QByteArray m;
    m.append(char(3)).append(char(incremental ? 1 : 0));
    putU16(m, 0);
    putU16(m, 0);
    putU16(m, quint16(m_width));
    putU16(m, quint16(m_height));
    m_client->send(m);
}

// ---- messages ----

void RfbWorker::messageLoop()
{
    for (;;) {
        const int type = u8();
        switch (type) {
        case 0:
            framebufferUpdate();
            break;
        case 1: { // SetColourMapEntries: not used with true colour
            skip(3);
            skip(6 * size_t(u16()));
            break;
        }
        case 2:
            emit bell();
            break;
        case 3: {
            skip(3);
            const quint32 len = u32();
            // keep at most 1 MB; the rest of an oversized clipboard is read and dropped
            const quint32 keep = qMin(len, quint32(1024 * 1024));
            const QByteArray text = bytes(keep);
            skip(len - keep);
            emit cutText(QString::fromLatin1(text));
            break;
        }
        default:
            throw fail(tr("Unknown message %1 from server").arg(type));
        }
    }
}

void RfbWorker::framebufferUpdate()
{
    skip(1);
    const int count = u16();
    bool full = false;
    for (int i = 0; count == 0xffff || i < count; ++i) {
        const int x = u16(), y = u16(), w = u16(), h = u16();
        const qint32 enc = s32();
        if (enc == EncLastRect)
            break;
        if (enc == EncDesktopSize) {
            resizeFramebuffer(w, h);
            full = true;
            continue;
        }
        if (w == 0 || h == 0)
            continue;
        if (x + w > m_width || y + h > m_height)
            throw fail(tr("Server sent a rectangle outside the screen"));
        switch (enc) {
        case EncRaw: decodeRaw(x, y, w, h); break;
        case EncCopyRect: decodeCopyRect(x, y, w, h); break;
        case EncHextile: decodeHextile(x, y, w, h); break;
        case EncZlib: decodeZlib(x, y, w, h); break;
        case EncTight: decodeTight(x, y, w, h); break;
        case EncZrle: decodeZrle(x, y, w, h); break;
        default:
            throw fail(tr("Server used unsupported encoding %1").arg(enc));
        }
    }
    emit updated();
    if (full)
        requestUpdate(false);
    else if (!m_client->m_pausedFlag)
        requestUpdate(true);
    else {
        m_client->m_updatePending = false; // resumed later by RfbClient::setPaused(false)
        // setPaused(false) may have run between the checks above and seen the old pending flag
        if (!m_client->m_pausedFlag && !m_client->m_updatePending.exchange(true))
            requestUpdate(true);
    }
}

// ---- drawing ----

void RfbWorker::blit(const QImage &img, int x, int y)
{
    QMutexLocker lock(&m_client->m_fbMutex);
    QImage &fb = m_client->m_fb;
    const int w = qMin(img.width(), fb.width() - x);
    const int h = qMin(img.height(), fb.height() - y);
    for (int row = 0; row < h; ++row)
        memcpy(fb.scanLine(y + row) + 4 * x, img.constScanLine(row), size_t(4 * w));
}

void RfbWorker::fill(int x, int y, int w, int h, quint32 color)
{
    QMutexLocker lock(&m_client->m_fbMutex);
    QImage &fb = m_client->m_fb;
    w = qMin(w, fb.width() - x);
    h = qMin(h, fb.height() - y);
    for (int row = 0; row < h; ++row) {
        quint32 *line = reinterpret_cast<quint32 *>(fb.scanLine(y + row)) + x;
        std::fill(line, line + w, color);
    }
}

void RfbWorker::decodeRaw(int x, int y, int w, int h)
{
    QImage img = newImage(w, h);
    QByteArray row(4 * w, Qt::Uninitialized);
    for (int r = 0; r < h; ++r) {
        readExact(row.data(), size_t(row.size()));
        const uchar *p = reinterpret_cast<const uchar *>(row.constData());
        quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
        for (int c = 0; c < w; ++c, p += 4)
            out[c] = pixel32(p);
    }
    blit(img, x, y);
}

void RfbWorker::decodeCopyRect(int x, int y, int w, int h)
{
    const int sx = u16(), sy = u16();
    QMutexLocker lock(&m_client->m_fbMutex);
    QImage &fb = m_client->m_fb;
    if (sx + w > fb.width() || sy + h > fb.height())
        throw fail(tr("Invalid CopyRect source"));
    const QImage src = fb.copy(sx, sy, w, h); // handles overlapping areas
    for (int row = 0; row < h; ++row)
        memcpy(fb.scanLine(y + row) + 4 * x, src.constScanLine(row), size_t(4 * w));
}

void RfbWorker::decodeHextile(int x, int y, int w, int h)
{
    QImage img = newImage(w, h);
    quint32 bg = 0xff000000u, fg = 0xffffffffu;
    uchar px[4];
    auto readPixel = [&]() { readExact(px, 4); return pixel32(px); };
    auto fillLocal = [&](int fx, int fy, int fw, int fh, quint32 c) {
        for (int r = fy; r < fy + fh && r < h; ++r) {
            quint32 *line = reinterpret_cast<quint32 *>(img.scanLine(r));
            for (int col = fx; col < fx + fw && col < w; ++col)
                line[col] = c;
        }
    };
    for (int ty = 0; ty < h; ty += 16) {
        const int th = qMin(16, h - ty);
        for (int tx = 0; tx < w; tx += 16) {
            const int tw = qMin(16, w - tx);
            const int sub = u8();
            if (sub & 1) { // raw tile
                for (int r = 0; r < th; ++r) {
                    quint32 *line = reinterpret_cast<quint32 *>(img.scanLine(ty + r)) + tx;
                    for (int c = 0; c < tw; ++c)
                        line[c] = readPixel();
                }
                continue;
            }
            if (sub & 2)
                bg = readPixel();
            if (sub & 4)
                fg = readPixel();
            fillLocal(tx, ty, tw, th, bg);
            if (sub & 8) {
                const int n = u8();
                for (int i = 0; i < n; ++i) {
                    const quint32 color = (sub & 16) ? readPixel() : fg;
                    const int xy = u8(), wh = u8();
                    const int sx = xy >> 4, sy = xy & 15, sw = (wh >> 4) + 1, sh = (wh & 15) + 1;
                    fillLocal(tx + sx, ty + sy, qMin(sw, tw - sx), qMin(sh, th - sy), color);
                }
            }
        }
    }
    blit(img, x, y);
}

QByteArray RfbWorker::inflateExact(z_stream &zs, const QByteArray &in, int outSize)
{
    // a little slack so trailing sync-flush markers are consumed and too-long data is detected
    QByteArray out(outSize + 64, Qt::Uninitialized);
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
    zs.avail_in = uInt(in.size());
    zs.next_out = reinterpret_cast<Bytef *>(out.data());
    zs.avail_out = uInt(out.size());
    while (zs.avail_in > 0) {
        const int r = inflate(&zs, Z_SYNC_FLUSH);
        if (r == Z_STREAM_END)
            break;
        if (r != Z_OK)
            throw fail(tr("Corrupt compressed data (zlib %1)").arg(r));
    }
    const int produced = out.size() - int(zs.avail_out);
    if (produced != outSize)
        throw fail(tr("Compressed data has the wrong size"));
    out.resize(outSize);
    return out;
}

QByteArray RfbWorker::inflateAll(z_stream &zs, const QByteArray &in, int maxOut)
{
    QByteArray out;
    out.resize(qMin(qMax(4096, in.size() * 4), maxOut + 1));
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
    zs.avail_in = uInt(in.size());
    int produced = 0;
    // keep going while input is left or the output filled up (zlib may still hold output then,
    // which would otherwise leak into the next rectangle)
    for (;;) {
        if (produced == out.size()) {
            if (out.size() > maxOut)
                throw fail(tr("Compressed data too large"));
            out.resize(int(qMin(qint64(out.size()) * 2, qint64(maxOut) + 1)));
        }
        zs.next_out = reinterpret_cast<Bytef *>(out.data() + produced);
        zs.avail_out = uInt(out.size() - produced);
        const int r = inflate(&zs, Z_SYNC_FLUSH);
        produced = out.size() - int(zs.avail_out);
        if (r == Z_STREAM_END || (r == Z_BUF_ERROR && zs.avail_in == 0))
            break; // Z_BUF_ERROR here: no input left and nothing more to output
        if (r != Z_OK)
            throw fail(tr("Corrupt compressed data (zlib %1)").arg(r));
        if (zs.avail_in == 0 && zs.avail_out > 0)
            break;
    }
    out.resize(produced);
    return out;
}

void RfbWorker::decodeZlib(int x, int y, int w, int h)
{
    const QByteArray data = inflateExact(m_zlib, bytes(u32()), 4 * w * h);
    QImage img = newImage(w, h);
    const uchar *p = reinterpret_cast<const uchar *>(data.constData());
    for (int r = 0; r < h; ++r) {
        quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
        for (int c = 0; c < w; ++c, p += 4)
            out[c] = pixel32(p);
    }
    blit(img, x, y);
}

quint32 RfbWorker::compactLength()
{
    quint32 b = u8(), len = b & 0x7f;
    if (b & 0x80) {
        b = u8();
        len |= (b & 0x7f) << 7;
        if (b & 0x80)
            len |= quint32(u8()) << 14;
    }
    return len;
}

void RfbWorker::decodeTight(int x, int y, int w, int h)
{
    const int ctl = u8();
    for (int i = 0; i < 4; ++i)
        if (ctl & (1 << i))
            inflateReset(&m_tightZ[i]);
    const int comp = ctl >> 4;

    if (comp == 8) { // fill
        uchar p[3];
        readExact(p, 3);
        fill(x, y, w, h, tpixel(p));
        return;
    }
    if (comp == 9) { // JPEG
        const QByteArray jpeg = bytes(compactLength());
        QImage img = QImage::fromData(jpeg, "JPEG");
        if (img.isNull())
            throw fail(tr("Could not decode JPEG data"));
        img = img.convertToFormat(QImage::Format_RGB32);
        if (img.width() > w || img.height() > h) // never draw outside the rectangle
            img = img.copy(0, 0, qMin(img.width(), w), qMin(img.height(), h));
        blit(img, x, y);
        return;
    }
    if (comp > 9)
        throw fail(tr("Unsupported Tight compression %1").arg(comp));

    const int stream = comp & 3;
    const int filter = (comp & 4) ? u8() : 0;
    QVector<quint32> palette;
    int dataSize;
    if (filter == 1) {
        const int colors = u8() + 1;
        const QByteArray pal = bytes(3 * size_t(colors));
        for (int i = 0; i < colors; ++i)
            palette << tpixel(reinterpret_cast<const uchar *>(pal.constData()) + 3 * i);
        dataSize = colors == 2 ? ((w + 7) / 8) * h : w * h;
    } else if (filter == 0 || filter == 2) {
        dataSize = 3 * w * h;
    } else {
        throw fail(tr("Unknown Tight filter %1").arg(filter));
    }
    const QByteArray data = dataSize < 12 ? bytes(dataSize)
                                          : inflateExact(m_tightZ[stream], bytes(compactLength()), dataSize);
    const uchar *d = reinterpret_cast<const uchar *>(data.constData());
    QImage img = newImage(w, h);

    if (filter == 1 && palette.size() == 2) {
        const int rowBytes = (w + 7) / 8;
        for (int r = 0; r < h; ++r) {
            quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
            for (int c = 0; c < w; ++c)
                out[c] = palette[(d[r * rowBytes + c / 8] >> (7 - c % 8)) & 1];
        }
    } else if (filter == 1) {
        for (int r = 0; r < h; ++r) {
            quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
            for (int c = 0; c < w; ++c) {
                const int idx = d[r * w + c];
                out[c] = idx < palette.size() ? palette[idx] : 0xff000000u;
            }
        }
    } else if (filter == 2) { // gradient: each value is a difference from left + up - upleft
        QVector<uchar> prev(3 * w, 0), cur(3 * w);
        for (int r = 0; r < h; ++r) {
            quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
            for (int c = 0; c < w; ++c) {
                for (int k = 0; k < 3; ++k) {
                    const int left = c > 0 ? cur[3 * (c - 1) + k] : 0;
                    const int up = prev[3 * c + k];
                    const int upLeft = c > 0 ? prev[3 * (c - 1) + k] : 0;
                    const int pred = qBound(0, left + up - upLeft, 255);
                    cur[3 * c + k] = uchar(pred + d[(r * w + c) * 3 + k]);
                }
                out[c] = tpixel(&cur[3 * c]);
            }
            prev.swap(cur);
        }
    } else {
        for (int r = 0; r < h; ++r) {
            quint32 *out = reinterpret_cast<quint32 *>(img.scanLine(r));
            for (int c = 0; c < w; ++c, d += 3)
                out[c] = tpixel(d);
        }
    }
    blit(img, x, y);
}

void RfbWorker::decodeZrle(int x, int y, int w, int h)
{
    // a tile needs at most 1 + 3 bytes per pixel; 1 MB of slack covers padded run lengths
    const qint64 tiles = qint64((w + 63) / 64) * ((h + 63) / 64);
    const int maxOut = int(qMin(qint64(w) * h * 4 + tiles * 64 + 1024 * 1024, qint64(512) * 1024 * 1024));
    const QByteArray data = inflateAll(m_zrle, bytes(u32()), maxOut);
    Reader rd(data);
    QImage img = newImage(w, h);
    quint32 pal[128];
    for (int ty = 0; ty < h; ty += 64) {
        const int th = qMin(64, h - ty);
        for (int tx = 0; tx < w; tx += 64) {
            const int tw = qMin(64, w - tx);
            const int total = tw * th;
            auto put = [&](int i, quint32 c) {
                reinterpret_cast<quint32 *>(img.scanLine(ty + i / tw))[tx + i % tw] = c;
            };
            const int sub = rd.u8();
            if (sub == 0) {
                for (int i = 0; i < total; ++i)
                    put(i, cpixel(rd.take(3)));
            } else if (sub == 1) {
                const quint32 c = cpixel(rd.take(3));
                for (int i = 0; i < total; ++i)
                    put(i, c);
            } else if (sub <= 16) {
                for (int i = 0; i < sub; ++i)
                    pal[i] = cpixel(rd.take(3));
                const int bits = sub == 2 ? 1 : sub <= 4 ? 2 : 4;
                const int mask = (1 << bits) - 1;
                for (int r = 0; r < th; ++r) {
                    int byte = 0, left = 0;
                    for (int c = 0; c < tw; ++c) {
                        if (left == 0) {
                            byte = rd.u8();
                            left = 8;
                        }
                        left -= bits;
                        const int idx = (byte >> left) & mask;
                        put(r * tw + c, idx < sub ? pal[idx] : 0xff000000u);
                    }
                }
            } else if (sub == 128) {
                for (int i = 0; i < total;) {
                    const quint32 c = cpixel(rd.take(3));
                    const int run = qMin(rd.runLength(), total - i);
                    for (int k = 0; k < run; ++k)
                        put(i++, c);
                }
            } else if (sub >= 130) {
                const int n = sub - 128;
                for (int i = 0; i < n; ++i)
                    pal[i] = cpixel(rd.take(3));
                for (int i = 0; i < total;) {
                    const int b = rd.u8();
                    const quint32 c = (b & 127) < n ? pal[b & 127] : 0xff000000u;
                    const int run = (b & 128) ? qMin(rd.runLength(), total - i) : 1;
                    for (int k = 0; k < run; ++k)
                        put(i++, c);
                }
            } else {
                throw fail(tr("Invalid ZRLE tile type %1").arg(sub));
            }
        }
    }
    blit(img, x, y);
}
