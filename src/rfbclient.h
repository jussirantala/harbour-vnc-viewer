#ifndef RFBCLIENT_H
#define RFBCLIENT_H

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QRect>
#include <QString>
#include <QThread>
#include <QVariantMap>
#include <atomic>

class RfbWorker;

// A VNC (RFB 3.3/3.7/3.8) client. The protocol runs on a worker thread with a blocking
// socket; input events are written from the GUI thread under a mutex.
class RfbClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY stateChanged)
    Q_PROPERTY(QString desktopName READ desktopName NOTIFY desktopNameChanged)
    Q_PROPERTY(QString serverVersion READ serverVersion NOTIFY stateChanged)
    Q_PROPERTY(int framebufferWidth READ framebufferWidth NOTIFY framebufferSizeChanged)
    Q_PROPERTY(int framebufferHeight READ framebufferHeight NOTIFY framebufferSizeChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY qualityChanged)
    Q_PROPERTY(bool authFailed READ authFailed NOTIFY stateChanged)

public:
    enum State { Disconnected, Connecting, Authenticating, Connected, Error };
    Q_ENUM(State)

    explicit RfbClient(QObject *parent = nullptr);
    ~RfbClient();

    State state() const { return m_state; }
    QString errorString() const { return m_error; }
    QString desktopName() const { return m_desktopName; }
    QString serverVersion() const { return m_serverVersion; }
    int framebufferWidth() const { return m_fbWidth; }
    int framebufferHeight() const { return m_fbHeight; }
    bool paused() const { return m_paused; }
    void setPaused(bool paused);
    int quality() const { return m_quality; }
    void setQuality(int quality);
    bool authFailed() const { return m_authFailed; }

    // thread-safe snapshot (implicitly shared) of the remote screen
    QImage framebuffer() const;

    Q_INVOKABLE void connectToServer(const QString &host, int port, const QString &password);
    Q_INVOKABLE void disconnectFromServer();

    // buttons: 1 left, 2 middle, 4 right, 8 wheel up, 16 wheel down
    Q_INVOKABLE void pointerEvent(int x, int y, int buttons);
    Q_INVOKABLE void click(int x, int y, int button);
    Q_INVOKABLE void scroll(int x, int y, int steps); // negative = up
    Q_INVOKABLE void keyEvent(quint32 keysym, bool down);
    Q_INVOKABLE void tapKey(quint32 keysym, const QList<int> &modifiers = QList<int>());
    Q_INVOKABLE void sendText(const QString &text, const QList<int> &modifiers = QList<int>());
    Q_INVOKABLE void sendClipboard(const QString &text);
    Q_INVOKABLE void refresh();

    // parse "vnc://host:port", "host:port", "host::port" or "host"; returns {host, port} or {}
    Q_INVOKABLE QVariantMap parseAddress(const QString &address) const;

signals:
    void stateChanged();
    void desktopNameChanged();
    void framebufferSizeChanged();
    void framebufferUpdated();
    void pausedChanged();
    void qualityChanged();
    void bell();
    void serverClipboard(const QString &text);

private:
    friend class RfbWorker;
    void setState(State state, const QString &error = QString());
    void send(const QByteArray &data);
    void sendUpdateRequest(bool incremental);

    State m_state = Disconnected;
    QString m_error;
    QString m_desktopName;
    QString m_serverVersion;
    int m_fbWidth = 0;
    int m_fbHeight = 0;
    bool m_paused = false;
    std::atomic<int> m_quality{6}; // also read by the worker thread
    bool m_authFailed = false;

    mutable QMutex m_fbMutex;
    QImage m_fb;
    QMutex m_sendMutex;
    std::atomic<int> m_fd{-1};
    std::atomic<bool> m_updatePending{false};
    std::atomic<bool> m_pausedFlag{false};
    int m_lastX = 0;
    int m_lastY = 0;
    RfbWorker *m_worker = nullptr;
};

#endif
