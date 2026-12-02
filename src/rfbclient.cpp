#include "rfbclient.h"
#include "rfbworker.h"

#include <QMutexLocker>
#include <QRegularExpression>
#include <QVariantMap>
#include <QtEndian>

#include <cerrno>
#include <sys/socket.h>

namespace {

const quint32 XK_Return = 0xff0d, XK_Tab = 0xff09, XK_BackSpace = 0xff08;

quint32 keysymForChar(uint ucs)
{
    if (ucs == '\n' || ucs == '\r')
        return XK_Return;
    if (ucs == '\t')
        return XK_Tab;
    if (ucs == '\b')
        return XK_BackSpace;
    if (ucs < 0x20 || (ucs >= 0x7f && ucs < 0xa0))
        return 0;
    if (ucs < 0x100)
        return ucs; // Latin-1 keysyms equal their code points
    return 0x01000000 | ucs;
}

} // namespace

RfbClient::RfbClient(QObject *parent) : QObject(parent) {}

RfbClient::~RfbClient()
{
    disconnectFromServer();
    if (m_worker) {
        m_worker->wait();
        delete m_worker;
    }
}

QImage RfbClient::framebuffer() const
{
    QMutexLocker lock(&m_fbMutex);
    return m_fb;
}

void RfbClient::setState(State state, const QString &error)
{
    if (state == m_state && error == m_error)
        return;
    m_state = state;
    m_error = error;
    emit stateChanged();
}

void RfbClient::connectToServer(const QString &host, int port, const QString &password)
{
    if (m_worker) {
        m_worker->disconnect(this);
        m_worker->abort = true;
        {
            QMutexLocker lock(&m_sendMutex);
            if (m_fd >= 0)
                ::shutdown(m_fd, SHUT_RDWR);
        }
        m_worker->wait();
        delete m_worker;
        m_worker = nullptr;
    }
    m_authFailed = false;
    m_desktopName.clear();
    m_serverVersion.clear();
    m_updatePending = true;
    emit desktopNameChanged();
    setState(Connecting);

    m_worker = new RfbWorker(this, host.trimmed(), port, password);
    connect(m_worker, &RfbWorker::stateUpdate, this, [this](int state, const QString &error, bool authFailed) {
        m_authFailed = authFailed;
        setState(State(state), error);
    });
    connect(m_worker, &RfbWorker::serverVersion, this, [this](const QString &v) {
        m_serverVersion = v;
        emit stateChanged();
    });
    connect(m_worker, &RfbWorker::desktopName, this, [this](const QString &name) {
        m_desktopName = name;
        emit desktopNameChanged();
    });
    connect(m_worker, &RfbWorker::sizeChanged, this, [this](int w, int h) {
        m_fbWidth = w;
        m_fbHeight = h;
        emit framebufferSizeChanged();
    });
    connect(m_worker, &RfbWorker::updated, this, &RfbClient::framebufferUpdated);
    connect(m_worker, &RfbWorker::bell, this, &RfbClient::bell);
    connect(m_worker, &RfbWorker::cutText, this, &RfbClient::serverClipboard);
    m_worker->start();
}

void RfbClient::disconnectFromServer()
{
    if (!m_worker)
        return;
    m_worker->abort = true;
    QMutexLocker lock(&m_sendMutex);
    if (m_fd >= 0)
        ::shutdown(m_fd, SHUT_RDWR);
}

void RfbClient::send(const QByteArray &data)
{
    QMutexLocker lock(&m_sendMutex);
    const int fd = m_fd;
    if (fd < 0)
        return;
    const char *p = data.constData();
    size_t left = size_t(data.size());
    while (left > 0) {
        const ssize_t n = ::send(fd, p, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return; // the reader thread notices the broken connection
        }
        p += n;
        left -= size_t(n);
    }
}

void RfbClient::sendUpdateRequest(bool incremental)
{
    if (m_state != Connected || m_fbWidth <= 0)
        return;
    QByteArray m(10, 0);
    m[0] = 3;
    m[1] = incremental ? 1 : 0;
    qToBigEndian<quint16>(quint16(m_fbWidth), reinterpret_cast<uchar *>(m.data() + 6));
    qToBigEndian<quint16>(quint16(m_fbHeight), reinterpret_cast<uchar *>(m.data() + 8));
    m_updatePending = true;
    send(m);
}

void RfbClient::setPaused(bool paused)
{
    if (paused == m_paused)
        return;
    m_paused = paused;
    m_pausedFlag = paused;
    // the worker stops asking for updates while paused; ask again when resuming
    if (!paused && !m_updatePending)
        sendUpdateRequest(true);
    emit pausedChanged();
}

void RfbClient::setQuality(int quality)
{
    quality = qBound(0, quality, 9);
    if (quality == m_quality)
        return;
    m_quality = quality;
    if (m_state == Connected)
        send(RfbWorker::encodingsMessage(quality));
    emit qualityChanged();
}

void RfbClient::refresh()
{
    sendUpdateRequest(false);
}

void RfbClient::pointerEvent(int x, int y, int buttons)
{
    x = qBound(0, x, qMax(0, m_fbWidth - 1));
    y = qBound(0, y, qMax(0, m_fbHeight - 1));
    m_lastX = x;
    m_lastY = y;
    QByteArray m(6, 0);
    m[0] = 5;
    m[1] = char(buttons);
    qToBigEndian<quint16>(quint16(x), reinterpret_cast<uchar *>(m.data() + 2));
    qToBigEndian<quint16>(quint16(y), reinterpret_cast<uchar *>(m.data() + 4));
    send(m);
}

void RfbClient::click(int x, int y, int button)
{
    pointerEvent(x, y, 0);
    pointerEvent(x, y, button);
    pointerEvent(x, y, 0);
}

void RfbClient::scroll(int x, int y, int steps)
{
    const int button = steps < 0 ? 8 : 16;
    for (int i = 0; i < qAbs(steps); ++i) {
        pointerEvent(x, y, button);
        pointerEvent(x, y, 0);
    }
}

void RfbClient::keyEvent(quint32 keysym, bool down)
{
    QByteArray m(8, 0);
    m[0] = 4;
    m[1] = down ? 1 : 0;
    qToBigEndian<quint32>(keysym, reinterpret_cast<uchar *>(m.data() + 4));
    send(m);
}

void RfbClient::tapKey(quint32 keysym, const QList<int> &modifiers)
{
    for (int mod : modifiers)
        keyEvent(quint32(mod), true);
    keyEvent(keysym, true);
    keyEvent(keysym, false);
    for (int i = modifiers.size() - 1; i >= 0; --i)
        keyEvent(quint32(modifiers.at(i)), false);
}

void RfbClient::sendText(const QString &text, const QList<int> &modifiers)
{
    for (uint ucs : text.toUcs4()) {
        const quint32 sym = keysymForChar(ucs);
        if (sym)
            tapKey(sym, modifiers);
    }
}

void RfbClient::sendClipboard(const QString &text)
{
    const QByteArray latin = text.toLatin1(); // the classic protocol only carries Latin-1
    QByteArray m(8, 0);
    m[0] = 6;
    qToBigEndian<quint32>(quint32(latin.size()), reinterpret_cast<uchar *>(m.data() + 4));
    send(m + latin);
}

QVariantMap RfbClient::parseAddress(const QString &address) const
{
    QString a = address.trimmed();
    a.remove(QRegularExpression(QStringLiteral("^vnc://"), QRegularExpression::CaseInsensitiveOption));
    while (a.endsWith(QLatin1Char('/')))
        a.chop(1);
    QString host = a;
    int port = 5900;
    bool ok = true;
    QRegularExpressionMatch m;
    if ((m = QRegularExpression(QStringLiteral("^\\[([^\\]]+)\\](?::(\\d+))?$")).match(a)).hasMatch()) {
        host = m.captured(1); // [IPv6]:port
        if (!m.captured(2).isEmpty())
            port = m.captured(2).toInt(&ok);
    } else if ((m = QRegularExpression(QStringLiteral("^([^:]+)::(\\d+)$")).match(a)).hasMatch()) {
        host = m.captured(1); // host::port (always a port number)
        port = m.captured(2).toInt(&ok);
    } else if ((m = QRegularExpression(QStringLiteral("^([^:]+):(\\d+)$")).match(a)).hasMatch()) {
        host = m.captured(1);
        port = m.captured(2).toInt(&ok);
        if (ok && port < 100)
            port += 5900; // host:1 means display 1
    } else if (a.count(QLatin1Char(':')) == 1) {
        ok = false;
    }
    QVariantMap r;
    if (!ok || host.isEmpty() || port <= 0 || port > 65535 || host.contains(QLatin1Char(' ')))
        return r;
    r.insert(QStringLiteral("host"), host);
    r.insert(QStringLiteral("port"), port);
    return r;
}
