#ifndef RFBWORKER_H
#define RFBWORKER_H

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QThread>
#include <atomic>
#include <zlib.h>

class RfbClient;

struct RfbError
{
    QString message;
    bool authFailed;
};

// Runs one connection: connect, handshake, then decode server messages until closed.
class RfbWorker : public QThread
{
    Q_OBJECT

public:
    RfbWorker(RfbClient *client, const QString &host, int port, const QString &password);
    ~RfbWorker();

    std::atomic<bool> abort{false};
    static QByteArray encodingsMessage(int quality);

signals:
    void stateUpdate(int state, const QString &error, bool authFailed);
    void serverVersion(const QString &version);
    void desktopName(const QString &name);
    void sizeChanged(int width, int height);
    void updated();
    void bell();
    void cutText(const QString &text);

protected:
    void run() override;

private:
    // socket input (buffered, blocking)
    void readExact(void *dst, size_t n);
    quint8 u8();
    quint16 u16();
    quint32 u32();
    qint32 s32();
    QByteArray bytes(size_t n);
    void skip(size_t n);
    QString reasonString();

    void connectSocket();
    void handshake();
    void tightSecurity();
    void vncAuth();
    void serverInit();
    void messageLoop();
    void framebufferUpdate();
    void requestUpdate(bool incremental);
    void resizeFramebuffer(int w, int h);

    // decoders; each produces pixels for one rectangle and blits them
    void decodeRaw(int x, int y, int w, int h);
    void decodeCopyRect(int x, int y, int w, int h);
    void decodeHextile(int x, int y, int w, int h);
    void decodeZlib(int x, int y, int w, int h);
    void decodeTight(int x, int y, int w, int h);
    void decodeZrle(int x, int y, int w, int h);
    void blit(const QImage &img, int x, int y);
    void fill(int x, int y, int w, int h, quint32 color);
    quint32 compactLength();

    QByteArray inflateExact(z_stream &zs, const QByteArray &in, int outSize);
    QByteArray inflateAll(z_stream &zs, const QByteArray &in, int maxOut);

    RfbClient *m_client;
    QString m_host;
    int m_port;
    QByteArray m_password;
    int m_fd = -1;
    int m_minor = 3;
    bool m_tight = false;
    int m_width = 0;
    int m_height = 0;

    QByteArray m_inBuf;
    int m_inPos = 0;
    int m_inLen = 0;

    z_stream m_zlib;
    z_stream m_zrle;
    z_stream m_tightZ[4];
};

#endif
