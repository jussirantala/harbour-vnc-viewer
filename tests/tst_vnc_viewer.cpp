// Tests for VNC Viewer's protocol code. Plain C++ with a tiny CHECK macro (no QtTest) so it builds
// wherever the app's own Qt modules are available. The RFB tests run the real RfbClient/RfbWorker
// against a scripted server on a loopback socket.

#include "des.h"
#include "rfbclient.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QStringList>
#include <QThread>
#include <QVariantMap>

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                              \
    } while (0)

#define CHECK_EQ(actual, expected)                                                     \
    do {                                                                               \
        ++g_checks;                                                                    \
        const long long a_ = (long long)(actual), e_ = (long long)(expected);          \
        if (a_ != e_) {                                                                \
            ++g_failures;                                                              \
            fprintf(stderr, "%s:%d: CHECK_EQ failed: %s is %lld (0x%llx), expected %lld (0x%llx)\n", \
                    __FILE__, __LINE__, #actual, a_, a_, e_, e_);                      \
        }                                                                              \
    } while (0)

bool waitFor(const std::function<bool()> &cond, int ms = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!cond()) {
        if (timer.elapsed() > ms)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return true;
}

void put8(QByteArray &b, int v) { b.append(char(v)); }
void put16(QByteArray &b, int v) { put8(b, v >> 8); put8(b, v); }
void put32(QByteArray &b, quint32 v) { put16(b, int(v >> 16)); put16(b, int(v & 0xffff)); }
// negotiated pixel format: 32 bpp little endian, B G R X
void putPixel(QByteArray &b, QRgb c) { put8(b, qBlue(c)); put8(b, qGreen(c)); put8(b, qRed(c)); put8(b, 0); }
// ZRLE CPIXEL: the three low bytes, little endian
void putCPixel(QByteArray &b, QRgb c) { put8(b, qBlue(c)); put8(b, qGreen(c)); put8(b, qRed(c)); }
// Tight TPIXEL: R G B
void putTPixel(QByteArray &b, QRgb c) { put8(b, qRed(c)); put8(b, qGreen(c)); put8(b, qBlue(c)); }

void putTightLength(QByteArray &b, int len)
{
    put8(b, (len & 0x7f) | (len > 0x7f ? 0x80 : 0));
    if (len > 0x7f) {
        put8(b, ((len >> 7) & 0x7f) | (len > 0x3fff ? 0x80 : 0));
        if (len > 0x3fff)
            put8(b, len >> 14);
    }
}

QByteArray rectHeader(int x, int y, int w, int h, qint32 encoding)
{
    QByteArray b;
    put16(b, x);
    put16(b, y);
    put16(b, w);
    put16(b, h);
    put32(b, quint32(encoding));
    return b;
}

const qint32 EncRaw = 0, EncCopyRect = 1, EncHextile = 5, EncZlib = 6, EncTight = 7, EncZrle = 16;
const qint32 EncDesktopSize = -223, EncLastRect = -224;

const QRgb Red = qRgb(255, 0, 0), Green = qRgb(0, 255, 0), Blue = qRgb(0, 0, 255);
const QRgb White = qRgb(255, 255, 255), Black = qRgb(0, 0, 0), Gray = qRgb(128, 128, 128);
const QRgb Orange = qRgb(250, 140, 20), Teal = qRgb(10, 120, 130);

// a server-side zlib stream; like real servers it keeps one stream per connection and flushes
class Deflater
{
public:
    Deflater() { memset(&m_z, 0, sizeof m_z); deflateInit(&m_z, 6); }
    ~Deflater() { deflateEnd(&m_z); }
    QByteArray operator()(const QByteArray &in)
    {
        QByteArray out;
        char buf[4096];
        m_z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
        m_z.avail_in = uInt(in.size());
        do {
            m_z.next_out = reinterpret_cast<Bytef *>(buf);
            m_z.avail_out = sizeof buf;
            deflate(&m_z, Z_SYNC_FLUSH);
            out.append(buf, int(sizeof buf - m_z.avail_out));
        } while (m_z.avail_out == 0);
        return out;
    }

private:
    z_stream m_z;
};

// one end of a loopback TCP connection, used to play the VNC server
class FakeServer
{
public:
    FakeServer()
    {
        m_listen = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(m_listen, reinterpret_cast<sockaddr *>(&a), sizeof a);
        ::listen(m_listen, 1);
        socklen_t len = sizeof a;
        ::getsockname(m_listen, reinterpret_cast<sockaddr *>(&a), &len);
        m_port = ntohs(a.sin_port);
    }
    ~FakeServer()
    {
        closeClient();
        ::close(m_listen);
    }
    int port() const { return m_port; }

    bool accept(int ms = 5000)
    {
        pollfd p = {m_listen, POLLIN, 0};
        if (poll(&p, 1, ms) <= 0)
            return false;
        m_fd = ::accept(m_listen, nullptr, nullptr);
        return m_fd >= 0;
    }
    void closeClient()
    {
        if (m_fd >= 0)
            ::close(m_fd);
        m_fd = -1;
    }
    void send(const QByteArray &data)
    {
        const char *p = data.constData();
        size_t left = size_t(data.size());
        while (left > 0) {
            const ssize_t n = ::send(m_fd, p, left, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return; // the client closed the connection; the test checks its state
            p += n;
            left -= size_t(n);
        }
    }
    // reads exactly n bytes, or fewer on timeout / close
    QByteArray read(int n, int ms = 5000)
    {
        QByteArray out;
        while (out.size() < n) {
            pollfd p = {m_fd, POLLIN, 0};
            if (poll(&p, 1, ms) <= 0)
                break;
            char buf[4096];
            const ssize_t r = ::recv(m_fd, buf, qMin(sizeof buf, size_t(n - out.size())), 0);
            if (r <= 0)
                break;
            out.append(buf, int(r));
        }
        return out;
    }

private:
    int m_listen = -1;
    int m_fd = -1;
    int m_port = 0;
};

const QByteArray kVersion38("RFB 003.008\n");

struct Session
{
    QStringList clipboard;
    int bells = 0;
    FakeServer server;
    RfbClient client; // destroyed first: stops the worker before the server socket closes

    Session()
    {
        QObject::connect(&client, &RfbClient::serverClipboard, [this](const QString &t) { clipboard << t; });
        QObject::connect(&client, &RfbClient::bell, [this]() { ++bells; });
    }

    // connects with security type None (RFB 3.8) and completes the init phase
    bool start(int w, int h, const QByteArray &name = "Test desktop")
    {
        client.connectToServer(QStringLiteral("127.0.0.1"), server.port(), QString());
        if (!server.accept())
            return false;
        server.send(kVersion38);
        if (server.read(12) != kVersion38)
            return false;
        server.send(QByteArray("\x01\x01", 2)); // one security type: None
        if (server.read(1) != QByteArray(1, 1))
            return false;
        server.send(QByteArray(4, 0)); // SecurityResult OK
        return init(w, h, name);
    }

    bool init(int w, int h, const QByteArray &name)
    {
        if (server.read(1) != QByteArray(1, 1)) // ClientInit, shared
            return false;
        QByteArray m;
        put16(m, w);
        put16(m, h);
        m.append(QByteArray(16, 0)); // server pixel format; the client sets its own
        put32(m, quint32(name.size()));
        m.append(name);
        server.send(m);
        // SetPixelFormat (20), SetEncodings (4 + 4 * 10), full FramebufferUpdateRequest (10)
        const QByteArray setup = server.read(74);
        if (setup.size() != 74 || setup[0] != 0 || setup[20] != 2 || setup[64] != 3 || setup[65] != 0)
            return false;
        return waitFor([this] { return client.state() == RfbClient::Connected; });
    }

    void sendUpdate(const QByteArray &rects, int count)
    {
        QByteArray m;
        put8(m, 0);
        put8(m, 0);
        put16(m, count);
        server.send(m + rects);
    }

    // sends one FramebufferUpdate; the client asks for the next one once it has drawn this one
    bool update(const QByteArray &rects, int count, bool incremental = true)
    {
        sendUpdate(rects, count);
        const QByteArray req = server.read(10);
        if (req.size() == 10 && req[0] == 3 && req[1] == char(incremental ? 1 : 0))
            return true;
        waitFor([this] { return client.state() != RfbClient::Connected; }, 200);
        fprintf(stderr, "  no update request; client state %d: %s\n", int(client.state()),
                qPrintable(client.errorString()));
        return false;
    }

    QRgb pixel(int x, int y) const { return client.framebuffer().pixel(x, y); }

    bool failsWith(const QString &fragment)
    {
        if (!waitFor([this] { return client.state() == RfbClient::Error; }))
            return false;
        if (!client.errorString().contains(fragment, Qt::CaseInsensitive)) {
            fprintf(stderr, "  unexpected error text: %s\n", qPrintable(client.errorString()));
            return false;
        }
        return true;
    }
};

QRgb opaque(QRgb c) { return c | 0xff000000u; }

// ---- DES / VNC authentication ----

void testDesVectors()
{
    // worked example from FIPS 46 and two other published single-block vectors
    CHECK_EQ(desEncryptBlock(0x0123456789ABCDEFull, 0x133457799BBCDFF1ull), 0x85E813540F0AB405ull);
    CHECK_EQ(desEncryptBlock(0x8787878787878787ull, 0x0E329232EA6D0D73ull), 0x0000000000000000ull);
    CHECK_EQ(desEncryptBlock(0x4E6F772069732074ull, 0x0123456789ABCDEFull), 0x3FA40E8A984D4815ull);
}

// challenge 00..0f with the dummy password "test"; the same vector is in tests/python/test_vnc_des.py
const uchar kVncResponse[16] = {0x51, 0xa8, 0x9f, 0xa0, 0x01, 0x3d, 0x72, 0xc6,
                                0x55, 0x01, 0x95, 0x13, 0xaf, 0x52, 0xc2, 0x0c};

void testVncChallenge()
{
    uint8_t c[16];
    for (int i = 0; i < 16; ++i)
        c[i] = uint8_t(i);
    vncEncryptChallenge(c, "test");
    CHECK(memcmp(c, kVncResponse, 16) == 0);

    // only the first 8 password characters are used
    uint8_t a[16], b[16];
    for (int i = 0; i < 16; ++i)
        a[i] = b[i] = uint8_t(16 + i);
    vncEncryptChallenge(a, "abcdefgh");
    vncEncryptChallenge(b, "abcdefghijk");
    CHECK(memcmp(a, b, 16) == 0);
}

// ---- address parsing ----

void checkAddress(const QString &input, const QString &host, int port)
{
    RfbClient client;
    const QVariantMap r = client.parseAddress(input);
    ++g_checks;
    if (r.value(QStringLiteral("host")).toString() != host || r.value(QStringLiteral("port")).toInt() != port) {
        ++g_failures;
        fprintf(stderr, "parseAddress(\"%s\") gave %s:%d, expected %s:%d\n", qPrintable(input),
                qPrintable(r.value(QStringLiteral("host")).toString()), r.value(QStringLiteral("port")).toInt(),
                qPrintable(host), port);
    }
}

void checkBadAddress(const QString &input)
{
    RfbClient client;
    ++g_checks;
    if (!client.parseAddress(input).isEmpty()) {
        ++g_failures;
        fprintf(stderr, "parseAddress(\"%s\") should be rejected\n", qPrintable(input));
    }
}

void testParseAddress()
{
    checkAddress(QStringLiteral("192.168.1.10"), QStringLiteral("192.168.1.10"), 5900);
    checkAddress(QStringLiteral("  pc.local  "), QStringLiteral("pc.local"), 5900);
    checkAddress(QStringLiteral("pc:1"), QStringLiteral("pc"), 5901);        // display number
    checkAddress(QStringLiteral("pc:5902"), QStringLiteral("pc"), 5902);
    checkAddress(QStringLiteral("pc::42"), QStringLiteral("pc"), 42);        // always a port
    checkAddress(QStringLiteral("vnc://pc:5901/"), QStringLiteral("pc"), 5901);
    checkAddress(QStringLiteral("VNC://pc"), QStringLiteral("pc"), 5900);
    checkAddress(QStringLiteral("[fe80::1]:5905"), QStringLiteral("fe80::1"), 5905);
    checkAddress(QStringLiteral("[::1]"), QStringLiteral("::1"), 5900);
    // what ServerDialog shows for an IPv6 computer must parse back unchanged
    checkAddress(QStringLiteral("[fd00::5]"), QStringLiteral("fd00::5"), 5900);
    checkAddress(QStringLiteral("[fd12:3456::10]:5901"), QStringLiteral("fd12:3456::10"), 5901);
    checkBadAddress(QString());
    checkBadAddress(QStringLiteral("pc:abc"));
    checkBadAddress(QStringLiteral("pc:70000"));
    checkBadAddress(QStringLiteral("my pc"));
}

// ---- handshake ----

void testNoAuth()
{
    Session s;
    CHECK(s.start(64, 48, "Desk"));
    CHECK_EQ(s.client.framebufferWidth(), 64);
    CHECK_EQ(s.client.framebufferHeight(), 48);
    CHECK(s.client.desktopName() == QStringLiteral("Desk"));
    CHECK(s.client.serverVersion() == QStringLiteral("3.8"));
    CHECK_EQ(opaque(s.pixel(0, 0)), Black);
}

void testVncAuth()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QStringLiteral("test"));
    CHECK(s.server.accept());
    s.server.send(kVersion38);
    CHECK(s.server.read(12) == kVersion38);
    s.server.send(QByteArray("\x02\x13\x02", 3)); // types 19 (VeNCrypt, unsupported) and 2 (VNC)
    CHECK(s.server.read(1) == QByteArray(1, 2));
    QByteArray challenge;
    for (int i = 0; i < 16; ++i)
        challenge.append(char(i));
    s.server.send(challenge);
    CHECK(s.server.read(16) == QByteArray(reinterpret_cast<const char *>(kVncResponse), 16));
    s.server.send(QByteArray(4, 0));
    CHECK(s.init(32, 32, "Auth"));
}

void testWrongPassword()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QStringLiteral("nottest"));
    CHECK(s.server.accept());
    s.server.send(kVersion38);
    s.server.read(12);
    s.server.send(QByteArray("\x01\x02", 2));
    s.server.read(1);
    s.server.send(QByteArray(16, 7));
    s.server.read(16);
    QByteArray m;
    put32(m, 1);
    put32(m, 13);
    m.append("Access denied");
    s.server.send(m);
    CHECK(s.failsWith(QStringLiteral("Access denied")));
    CHECK(s.client.authFailed());
}

void testMissingPassword()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QString());
    CHECK(s.server.accept());
    s.server.send(kVersion38);
    s.server.read(12);
    s.server.send(QByteArray("\x01\x02", 2));
    s.server.read(1);
    s.server.send(QByteArray(16, 7));
    CHECK(s.failsWith(QStringLiteral("Password required")));
    CHECK(s.client.authFailed());
}

void testRfb33()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QString());
    CHECK(s.server.accept());
    s.server.send("RFB 003.003\n");
    CHECK(s.server.read(12) == QByteArray("RFB 003.003\n"));
    QByteArray m;
    put32(m, 1); // the server picks None; no SecurityResult follows in 3.3
    s.server.send(m);
    CHECK(s.init(16, 16, "Old"));
    CHECK(s.client.serverVersion() == QStringLiteral("3.3"));
}

void testOnlyUnsupportedSecurity()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QString());
    CHECK(s.server.accept());
    s.server.send(kVersion38);
    s.server.read(12);
    s.server.send(QByteArray("\x02\x05\x13", 3)); // RA2 and VeNCrypt only
    CHECK(s.failsWith(QStringLiteral("unsupported security types (5, 19)")));
}

void testNotVnc()
{
    Session s;
    s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QString());
    CHECK(s.server.accept());
    s.server.send("HTTP/1.1 400");
    CHECK(s.failsWith(QStringLiteral("Not a VNC server")));
}

void testLongDesktopName()
{
    Session s;
    // longer than the 4096 bytes kept; the rest must be skipped to stay in sync
    CHECK(s.start(8, 8, QByteArray(5000, 'n')));
    CHECK_EQ(s.client.desktopName().size(), 4096);
    QByteArray r = rectHeader(0, 0, 1, 1, EncRaw);
    putPixel(r, Red);
    CHECK(s.update(r, 1));
    CHECK_EQ(opaque(s.pixel(0, 0)), Red);
}

// ---- encodings ----

void testRawAndCopyRect()
{
    Session s;
    CHECK(s.start(8, 8));
    QByteArray r = rectHeader(1, 2, 2, 2, EncRaw);
    putPixel(r, Red);
    putPixel(r, Green);
    putPixel(r, Blue);
    putPixel(r, White);
    QByteArray c = rectHeader(4, 4, 2, 2, EncCopyRect);
    put16(c, 1);
    put16(c, 2);
    CHECK(s.update(r + c, 2));
    CHECK_EQ(opaque(s.pixel(1, 2)), Red);
    CHECK_EQ(opaque(s.pixel(2, 2)), Green);
    CHECK_EQ(opaque(s.pixel(1, 3)), Blue);
    CHECK_EQ(opaque(s.pixel(2, 3)), White);
    CHECK_EQ(opaque(s.pixel(4, 4)), Red);
    CHECK_EQ(opaque(s.pixel(5, 5)), White);
    CHECK_EQ(opaque(s.pixel(0, 0)), Black);

    // overlapping CopyRect: shift the 2x2 block one pixel right
    QByteArray o = rectHeader(2, 2, 2, 2, EncCopyRect);
    put16(o, 1);
    put16(o, 2);
    CHECK(s.update(o, 1));
    CHECK_EQ(opaque(s.pixel(2, 2)), Red);
    CHECK_EQ(opaque(s.pixel(3, 2)), Green);
    CHECK_EQ(opaque(s.pixel(3, 3)), White);
}

void testHextile()
{
    Session s;
    CHECK(s.start(32, 8));
    QByteArray r = rectHeader(0, 0, 20, 4, EncHextile); // tiles 16x4 and 4x4
    // tile 1: background blue, foreground green, one 2x2 subrect at (1,1)
    put8(r, 2 | 4 | 8);
    putPixel(r, Blue);
    putPixel(r, Green);
    put8(r, 1);
    put8(r, 0x11);
    put8(r, 0x11);
    // tile 2: raw pixels, white except a red top-left corner
    put8(r, 1);
    for (int i = 0; i < 16; ++i)
        putPixel(r, i == 0 ? Red : White);
    CHECK(s.update(r, 1));
    CHECK_EQ(opaque(s.pixel(0, 0)), Blue);
    CHECK_EQ(opaque(s.pixel(1, 1)), Green);
    CHECK_EQ(opaque(s.pixel(2, 2)), Green);
    CHECK_EQ(opaque(s.pixel(3, 3)), Blue);
    CHECK_EQ(opaque(s.pixel(15, 3)), Blue);
    CHECK_EQ(opaque(s.pixel(16, 0)), Red);
    CHECK_EQ(opaque(s.pixel(19, 3)), White);
    CHECK_EQ(opaque(s.pixel(20, 0)), Black);

    // coloured subrects that reach past the tile are clipped to it
    QByteArray t = rectHeader(24, 4, 4, 4, EncHextile);
    put8(t, 2 | 8 | 16);
    putPixel(t, Blue);
    put8(t, 1);
    putPixel(t, Orange);
    put8(t, 0x22);
    put8(t, 0xff);
    CHECK(s.update(t, 1));
    CHECK_EQ(opaque(s.pixel(24, 4)), Blue);
    CHECK_EQ(opaque(s.pixel(26, 6)), Orange);
    CHECK_EQ(opaque(s.pixel(27, 7)), Orange);
    CHECK_EQ(opaque(s.pixel(28, 7)), Black);
}

void testZlib()
{
    Session s;
    CHECK(s.start(8, 8));
    Deflater z;
    for (QRgb color : {Red, Teal}) { // the second rectangle continues the same zlib stream
        QByteArray pixels;
        for (int i = 0; i < 3 * 2; ++i)
            putPixel(pixels, color);
        const QByteArray packed = z(pixels);
        QByteArray r = rectHeader(color == Red ? 0 : 4, 0, 3, 2, EncZlib);
        put32(r, quint32(packed.size()));
        CHECK(s.update(r + packed, 1));
    }
    CHECK_EQ(opaque(s.pixel(0, 0)), Red);
    CHECK_EQ(opaque(s.pixel(2, 1)), Red);
    CHECK_EQ(opaque(s.pixel(3, 0)), Black);
    CHECK_EQ(opaque(s.pixel(6, 1)), Teal);
}

QByteArray zrleRect(Deflater &z, int x, int y, int w, int h, const QByteArray &tiles)
{
    const QByteArray packed = z(tiles);
    QByteArray r = rectHeader(x, y, w, h, EncZrle);
    put32(r, quint32(packed.size()));
    return r + packed;
}

void testZrle()
{
    Session s;
    CHECK(s.start(80, 80));
    Deflater z;

    // 66x2: a solid 64x2 tile, then a 2x2 tile with a 1-bit packed palette
    QByteArray t;
    put8(t, 1);
    putCPixel(t, Orange);
    put8(t, 2);
    putCPixel(t, Blue);
    putCPixel(t, Green);
    put8(t, 0x80); // row 0: green, blue
    put8(t, 0x40); // row 1: blue, green
    CHECK(s.update(zrleRect(z, 0, 0, 66, 2, t), 1));
    CHECK_EQ(opaque(s.pixel(0, 0)), Orange);
    CHECK_EQ(opaque(s.pixel(63, 1)), Orange);
    CHECK_EQ(opaque(s.pixel(64, 0)), Green);
    CHECK_EQ(opaque(s.pixel(65, 0)), Blue);
    CHECK_EQ(opaque(s.pixel(64, 1)), Blue);
    CHECK_EQ(opaque(s.pixel(65, 1)), Green);

    // plain RLE, raw, and palette RLE tiles in one update
    QByteArray rle;
    put8(rle, 128);
    putCPixel(rle, Red);
    put8(rle, 2); // run of 3
    putCPixel(rle, White);
    put8(rle, 0); // run of 1
    QByteArray raw;
    put8(raw, 0);
    putCPixel(raw, Teal);
    putCPixel(raw, Gray);
    putCPixel(raw, Red);
    QByteArray prle;
    put8(prle, 130);
    putCPixel(prle, Blue);
    putCPixel(prle, Orange);
    put8(prle, 0x80); // blue, run follows
    put8(prle, 1);    // run of 2
    put8(prle, 1);    // one orange
    put8(prle, 0);    // one blue
    // separate statements: the shared zlib stream must compress the rectangles in order
    QByteArray rects = zrleRect(z, 0, 10, 4, 1, rle);
    rects += zrleRect(z, 0, 11, 3, 1, raw);
    rects += zrleRect(z, 0, 12, 4, 1, prle);
    CHECK(s.update(rects, 3));
    CHECK_EQ(opaque(s.pixel(0, 10)), Red);
    CHECK_EQ(opaque(s.pixel(2, 10)), Red);
    CHECK_EQ(opaque(s.pixel(3, 10)), White);
    CHECK_EQ(opaque(s.pixel(0, 11)), Teal);
    CHECK_EQ(opaque(s.pixel(1, 11)), Gray);
    CHECK_EQ(opaque(s.pixel(2, 11)), Red);
    CHECK_EQ(opaque(s.pixel(0, 12)), Blue);
    CHECK_EQ(opaque(s.pixel(1, 12)), Blue);
    CHECK_EQ(opaque(s.pixel(2, 12)), Orange);
    CHECK_EQ(opaque(s.pixel(3, 12)), Blue);

    // a raw 64x64 tile inflates to more than the first output buffer; the stream must stay in sync
    QByteArray big;
    put8(big, 0);
    for (int i = 0; i < 64 * 64; ++i)
        putCPixel(big, i == 64 * 64 - 1 ? Red : Gray);
    CHECK(s.update(zrleRect(z, 16, 16, 64, 64, big), 1));
    CHECK_EQ(opaque(s.pixel(16, 16)), Gray);
    CHECK_EQ(opaque(s.pixel(79, 79)), Red);

    // a run length far beyond the tile is clipped, not overflowed
    QByteArray longRun;
    put8(longRun, 128);
    putCPixel(longRun, Teal);
    longRun.append(QByteArray(100000, char(255)));
    put8(longRun, 0);
    CHECK(s.update(zrleRect(z, 0, 20, 8, 8, longRun), 1));
    CHECK_EQ(opaque(s.pixel(7, 27)), Teal);
    CHECK(s.client.state() == RfbClient::Connected);
}

QByteArray tightBasic(Deflater &z, int x, int y, int w, int h, int stream, int filter, const QByteArray &head,
                      const QByteArray &data)
{
    QByteArray r = rectHeader(x, y, w, h, EncTight);
    put8(r, (filter >= 0 ? 0x40 | (stream << 4) : (stream << 4)));
    if (filter >= 0)
        put8(r, filter);
    r += head;
    if (data.size() < 12) {
        r += data;
    } else {
        const QByteArray packed = z(data);
        putTightLength(r, packed.size());
        r += packed;
    }
    return r;
}

void testTight()
{
    Session s;
    CHECK(s.start(32, 32));
    Deflater z0, z1, z2, z3;

    // fill
    QByteArray fill = rectHeader(0, 0, 4, 4, EncTight);
    put8(fill, 0x80);
    putTPixel(fill, Orange);
    // copy filter, short enough to be sent uncompressed (6 bytes)
    QByteArray few;
    putTPixel(few, Red);
    putTPixel(few, Blue);
    // copy filter (implicit), compressed on stream 0
    QByteArray many;
    for (QRgb c : {Red, Green, Blue, White})
        putTPixel(many, c);
    QByteArray rects = fill;
    rects += tightBasic(z0, 4, 0, 2, 1, 0, -1, QByteArray(), few);
    rects += tightBasic(z0, 8, 0, 2, 2, 0, -1, QByteArray(), many);
    CHECK(s.update(rects, 3));
    CHECK_EQ(opaque(s.pixel(0, 0)), Orange);
    CHECK_EQ(opaque(s.pixel(3, 3)), Orange);
    CHECK_EQ(opaque(s.pixel(4, 0)), Red);
    CHECK_EQ(opaque(s.pixel(5, 0)), Blue);
    CHECK_EQ(opaque(s.pixel(8, 0)), Red);
    CHECK_EQ(opaque(s.pixel(9, 0)), Green);
    CHECK_EQ(opaque(s.pixel(8, 1)), Blue);
    CHECK_EQ(opaque(s.pixel(9, 1)), White);

    // two-colour palette: 1 bit per pixel, rows padded to whole bytes (10x2 -> 2 bytes a row)
    QByteArray pal2;
    put8(pal2, 1);
    putTPixel(pal2, Black);
    putTPixel(pal2, White);
    QByteArray bits;
    put8(bits, 0xaa); put8(bits, 0x80); // row 0: alternating, starting white
    put8(bits, 0x00); put8(bits, 0x00); // row 1: all black
    QByteArray bitmap = bits + bits + bits; // 6 rows -> 12 bytes, compressed on stream 1
    CHECK(s.update(tightBasic(z1, 0, 8, 10, 6, 1, 1, pal2, bitmap), 1));
    CHECK_EQ(opaque(s.pixel(0, 8)), White);
    CHECK_EQ(opaque(s.pixel(1, 8)), Black);
    CHECK_EQ(opaque(s.pixel(8, 8)), White);
    CHECK_EQ(opaque(s.pixel(9, 8)), Black);
    CHECK_EQ(opaque(s.pixel(0, 9)), Black);
    CHECK_EQ(opaque(s.pixel(8, 12)), White);

    // larger palette: one byte per pixel; indexes past the palette draw black
    QByteArray pal3;
    put8(pal3, 2);
    putTPixel(pal3, Red);
    putTPixel(pal3, Green);
    putTPixel(pal3, Blue);
    QByteArray idx;
    for (int i = 0; i < 16; ++i)
        put8(idx, i == 15 ? 9 : i % 3);
    CHECK(s.update(tightBasic(z2, 16, 0, 4, 4, 2, 1, pal3, idx), 1));
    CHECK_EQ(opaque(s.pixel(16, 0)), Red);
    CHECK_EQ(opaque(s.pixel(17, 0)), Green);
    CHECK_EQ(opaque(s.pixel(18, 0)), Blue);
    CHECK_EQ(opaque(s.pixel(19, 3)), Black);

    // gradient filter: values are differences from the prediction left + up - upleft
    const QRgb px[2][2] = {{qRgb(10, 20, 30), qRgb(40, 50, 60)}, {qRgb(200, 100, 0), qRgb(250, 250, 250)}};
    QByteArray grad;
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 2; ++c)
            for (int k = 0; k < 3; ++k) {
                auto comp = [&](int rr, int cc) {
                    if (rr < 0 || cc < 0)
                        return 0;
                    const QRgb v = px[rr][cc];
                    return k == 0 ? qRed(v) : k == 1 ? qGreen(v) : qBlue(v);
                };
                const int pred = qBound(0, comp(r, c - 1) + comp(r - 1, c) - comp(r - 1, c - 1), 255);
                put8(grad, comp(r, c) - pred);
            }
    CHECK(s.update(tightBasic(z3, 20, 20, 2, 2, 3, 2, QByteArray(), grad), 1));
    CHECK_EQ(opaque(s.pixel(20, 20)), opaque(px[0][0]));
    CHECK_EQ(opaque(s.pixel(21, 20)), opaque(px[0][1]));
    CHECK_EQ(opaque(s.pixel(20, 21)), opaque(px[1][0]));
    CHECK_EQ(opaque(s.pixel(21, 21)), opaque(px[1][1]));

    // resetting stream 0 (control bit 0) and starting a fresh zlib stream there
    Deflater fresh;
    QByteArray again;
    for (int i = 0; i < 4; ++i)
        putTPixel(again, Teal);
    QByteArray reset = tightBasic(fresh, 24, 24, 2, 2, 0, -1, QByteArray(), again);
    reset[12] = char(reset[12] | 0x01);
    CHECK(s.update(reset, 1));
    CHECK_EQ(opaque(s.pixel(25, 25)), Teal);

    // JPEG
    QImage solid(16, 16, QImage::Format_RGB32);
    solid.fill(Gray);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    if (solid.save(&buffer, "JPEG", 100)) {
        QByteArray jpeg = rectHeader(16, 16, 16, 16, EncTight);
        put8(jpeg, 0x90);
        putTightLength(jpeg, buffer.data().size());
        jpeg += buffer.data();
        CHECK(s.update(jpeg, 1));
        const QRgb p = s.pixel(24, 24);
        CHECK(qAbs(qRed(p) - 128) <= 4 && qAbs(qGreen(p) - 128) <= 4 && qAbs(qBlue(p) - 128) <= 4);
    } else {
        printf("  (JPEG part skipped: no Qt JPEG image plugin)\n");
    }
    CHECK(s.client.state() == RfbClient::Connected);
}

void testDesktopSizeAndLastRect()
{
    Session s;
    CHECK(s.start(16, 16));
    // the client asks for a full update after a resize
    CHECK(s.update(rectHeader(0, 0, 40, 30, EncDesktopSize), 1, false));
    CHECK(waitFor([&s] { return s.client.framebufferWidth() == 40; }));
    CHECK_EQ(s.client.framebufferHeight(), 30);
    CHECK_EQ(s.client.framebuffer().width(), 40);

    // rectangle count 0xffff: rectangles follow until a LastRect
    QByteArray r = rectHeader(39, 29, 1, 1, EncRaw);
    putPixel(r, Green);
    CHECK(s.update(r + rectHeader(0, 0, 0, 0, EncLastRect), 0xffff));
    CHECK_EQ(opaque(s.pixel(39, 29)), Green);
}

void testServerMessages()
{
    Session s;
    CHECK(s.start(8, 8));
    QByteArray m;
    put8(m, 2); // Bell
    put8(m, 3); // ServerCutText
    m.append(QByteArray(3, 0));
    put32(m, 5);
    m.append("h\xe9llo", 5); // Latin-1
    put8(m, 1); // SetColourMapEntries: ignored with true colour
    put8(m, 0);
    put16(m, 0);
    put16(m, 2);
    m.append(QByteArray(12, 0));
    s.server.send(m);
    CHECK(waitFor([&s] { return s.bells == 1 && s.clipboard.size() == 1; }));
    CHECK(s.clipboard.value(0) == QString::fromLatin1("h\xe9llo"));
    CHECK(s.client.state() == RfbClient::Connected);

    // clipboard text beyond 1 MB is dropped, and the stream stays in sync (the Bell still arrives)
    const int hugeLen = 1024 * 1024 + 1000;
    QByteArray big;
    put8(big, 3);
    big.append(QByteArray(3, 0));
    put32(big, quint32(hugeLen));
    big.append(QByteArray(hugeLen, 'x'));
    put8(big, 2);
    s.server.send(big);
    CHECK(waitFor([&s] { return s.bells == 2 && s.clipboard.size() == 2; }));
    CHECK_EQ(s.clipboard.value(1).size(), 1024 * 1024);
    CHECK(s.client.state() == RfbClient::Connected);
}

void testClientMessages()
{
    Session s;
    CHECK(s.start(100, 50));
    s.client.pointerEvent(10, 300, 1); // clamped to the screen
    CHECK(s.server.read(6) == QByteArray("\x05\x01\x00\x0a\x00\x31", 6));
    s.client.keyEvent(0xff0d, true);
    CHECK(s.server.read(8) == QByteArray("\x04\x01\x00\x00\x00\x00\xff\x0d", 8));
    s.client.sendText(QString::fromUtf8("\xe2\x82\xac")); // euro sign: Unicode keysym, down + up
    CHECK(s.server.read(16) == QByteArray("\x04\x01\x00\x00\x01\x00\x20\xac\x04\x00\x00\x00\x01\x00\x20\xac", 16));
    s.client.sendClipboard(QStringLiteral("hi"));
    CHECK(s.server.read(10) == QByteArray("\x06\x00\x00\x00\x00\x00\x00\x02hi", 10));
    s.client.setQuality(3);
    const QByteArray enc = s.server.read(44);
    CHECK_EQ(enc.size(), 44);
    CHECK(enc.mid(4 + 4 * 8, 4) == QByteArray("\xff\xff\xff\xe3", 4)); // -32 + 3
}

void testPause()
{
    Session s;
    CHECK(s.start(8, 8));
    s.client.setPaused(true);
    QByteArray r = rectHeader(0, 0, 1, 1, EncRaw);
    putPixel(r, Red);
    s.sendUpdate(r, 1);
    CHECK(s.server.read(10, 300).isEmpty()); // no new request while paused
    CHECK(waitFor([&s] { return s.client.framebuffer().pixel(0, 0) == qRgb(255, 0, 0); }));
    s.client.setPaused(false);
    const QByteArray req = s.server.read(10);
    CHECK(req.size() == 10 && req[0] == 3 && req[1] == 1);
}

void testDisconnect()
{
    Session s;
    CHECK(s.start(8, 8));
    s.client.disconnectFromServer();
    CHECK(waitFor([&s] { return s.client.state() == RfbClient::Disconnected; }));
}

// ---- malformed server data: the client reports an error and never crashes ----

void testRectOutsideScreen()
{
    Session s;
    CHECK(s.start(64, 64));
    QByteArray r = rectHeader(60, 0, 10, 1, EncRaw);
    s.sendUpdate(r, 1);
    CHECK(s.failsWith(QStringLiteral("outside the screen")));
}

void testBadCopyRectSource()
{
    Session s;
    CHECK(s.start(16, 16));
    QByteArray r = rectHeader(0, 0, 8, 8, EncCopyRect);
    put16(r, 12);
    put16(r, 0);
    s.sendUpdate(r, 1);
    CHECK(s.failsWith(QStringLiteral("CopyRect")));
}

void testBadScreenSize()
{
    {
        Session s;
        CHECK(s.start(16, 16));
        s.sendUpdate(rectHeader(0, 0, 20000, 10, EncDesktopSize), 1);
        CHECK(s.failsWith(QStringLiteral("Invalid screen size")));
    }
    {
        Session s;
        s.client.connectToServer(QStringLiteral("127.0.0.1"), s.server.port(), QString());
        CHECK(s.server.accept());
        s.server.send(kVersion38);
        s.server.read(12);
        s.server.send(QByteArray("\x01\x01", 2));
        s.server.read(1);
        s.server.send(QByteArray(4, 0));
        s.server.read(1);
        QByteArray init(4, 0); // 0x0
        init.append(QByteArray(20, 0));
        s.server.send(init);
        CHECK(s.failsWith(QStringLiteral("Invalid screen size")));
    }
}

void testUnknownMessageAndEncoding()
{
    {
        Session s;
        CHECK(s.start(8, 8));
        s.server.send(QByteArray(1, char(200)));
        CHECK(s.failsWith(QStringLiteral("Unknown message 200")));
    }
    {
        Session s;
        CHECK(s.start(8, 8));
        s.sendUpdate(rectHeader(0, 0, 1, 1, 99), 1);
        CHECK(s.failsWith(QStringLiteral("unsupported encoding 99")));
    }
}

void testCorruptCompressedData()
{
    {
        Session s;
        CHECK(s.start(8, 8));
        QByteArray r = rectHeader(0, 0, 2, 2, EncZlib);
        put32(r, 8);
        r.append("garbage!");
        s.sendUpdate(r, 1);
        CHECK(s.failsWith(QStringLiteral("compressed data")));
    }
    {
        Session s; // valid zlib data, but less than the rectangle needs
        CHECK(s.start(8, 8));
        Deflater z;
        const QByteArray packed = z(QByteArray(4, 0));
        QByteArray r = rectHeader(0, 0, 2, 2, EncZlib);
        put32(r, quint32(packed.size()));
        s.sendUpdate(r + packed, 1);
        CHECK(s.failsWith(QStringLiteral("wrong size")));
    }
    {
        Session s;
        CHECK(s.start(8, 8));
        Deflater z;
        QByteArray t;
        put8(t, 0); // raw tile with only one pixel
        putCPixel(t, Red);
        s.sendUpdate(zrleRect(z, 0, 0, 4, 4, t), 1);
        CHECK(s.failsWith(QStringLiteral("Truncated ZRLE")));
    }
    {
        Session s;
        CHECK(s.start(8, 8));
        Deflater z;
        s.sendUpdate(zrleRect(z, 0, 0, 4, 4, QByteArray(1, char(17))), 1);
        CHECK(s.failsWith(QStringLiteral("Invalid ZRLE tile type 17")));
    }
    {
        // far more data than a 4x4 rectangle can need is refused instead of inflated
        Session s;
        CHECK(s.start(8, 8));
        Deflater z;
        s.sendUpdate(zrleRect(z, 0, 0, 4, 4, QByteArray(8 * 1024 * 1024, char(0))), 1);
        CHECK(s.failsWith(QStringLiteral("Compressed data too large")));
    }
    {
        Session s;
        CHECK(s.start(8, 8));
        Deflater z;
        s.sendUpdate(tightBasic(z, 0, 0, 2, 2, 0, 3, QByteArray(), QByteArray(4, 0)), 1);
        CHECK(s.failsWith(QStringLiteral("Unknown Tight filter 3")));
    }
    {
        Session s;
        CHECK(s.start(8, 8));
        QByteArray r = rectHeader(0, 0, 2, 2, EncTight);
        put8(r, 0x90);
        putTightLength(r, 10);
        r.append("not a jpeg");
        s.sendUpdate(r, 1);
        CHECK(s.failsWith(QStringLiteral("JPEG")));
    }
}

void testServerClosesMidRectangle()
{
    Session s;
    CHECK(s.start(8, 8));
    QByteArray r = rectHeader(0, 0, 4, 4, EncRaw);
    putPixel(r, Red);
    s.sendUpdate(r, 1);
    s.server.closeClient();
    CHECK(s.failsWith(QStringLiteral("closed the connection")));
}

struct Test
{
    const char *name;
    void (*run)();
};

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const Test tests[] = {
        {"DES vectors", testDesVectors},
        {"VNC challenge", testVncChallenge},
        {"parseAddress", testParseAddress},
        {"no authentication", testNoAuth},
        {"VNC authentication", testVncAuth},
        {"wrong password", testWrongPassword},
        {"missing password", testMissingPassword},
        {"RFB 3.3", testRfb33},
        {"only unsupported security", testOnlyUnsupportedSecurity},
        {"not a VNC server", testNotVnc},
        {"long desktop name", testLongDesktopName},
        {"Raw and CopyRect", testRawAndCopyRect},
        {"Hextile", testHextile},
        {"Zlib", testZlib},
        {"ZRLE", testZrle},
        {"Tight", testTight},
        {"DesktopSize and LastRect", testDesktopSizeAndLastRect},
        {"server messages", testServerMessages},
        {"client messages", testClientMessages},
        {"pause", testPause},
        {"disconnect", testDisconnect},
        {"rectangle outside the screen", testRectOutsideScreen},
        {"bad CopyRect source", testBadCopyRectSource},
        {"bad screen size", testBadScreenSize},
        {"unknown message and encoding", testUnknownMessageAndEncoding},
        {"corrupt compressed data", testCorruptCompressedData},
        {"server closes mid-rectangle", testServerClosesMidRectangle},
    };
    for (const Test &t : tests) {
        const int before = g_failures;
        t.run();
        printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", t.name);
        fflush(stdout);
    }
    printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
