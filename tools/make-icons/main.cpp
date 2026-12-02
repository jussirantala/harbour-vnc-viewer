// Renders the VNCfish launcher icon: teal disc, white monitor with a small fish on its screen.
// Usage: make-icons <outdir>   (writes <outdir>/<N>x<N>/harbour-vncfish.png)
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

static bool render(int size, const QString &out)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal u = size / 100.0;

    QRadialGradient bg(QPointF(35 * u, 30 * u), 75 * u);
    bg.setColorAt(0, QColor("#1f8a9c"));
    bg.setColorAt(1, QColor("#0b4552"));
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawEllipse(QRectF(3 * u, 3 * u, 94 * u, 94 * u));

    // monitor frame, screen, stand
    p.setBrush(QColor("#ffffff"));
    p.drawRoundedRect(QRectF(20 * u, 24 * u, 60 * u, 42 * u), 4 * u, 4 * u);
    p.setBrush(QColor("#0e3440"));
    p.drawRoundedRect(QRectF(24.5 * u, 28.5 * u, 51 * u, 33 * u), 2 * u, 2 * u);
    p.setBrush(QColor("#ffffff"));
    QPainterPath stand;
    stand.moveTo(45 * u, 66 * u);
    stand.lineTo(55 * u, 66 * u);
    stand.lineTo(58 * u, 74 * u);
    stand.lineTo(42 * u, 74 * u);
    stand.closeSubpath();
    p.drawPath(stand);
    p.drawRoundedRect(QRectF(35 * u, 73 * u, 30 * u, 4 * u), 2 * u, 2 * u);

    // fish on the screen
    p.setBrush(QColor("#ffb43c"));
    p.drawEllipse(QRectF(36 * u, 38 * u, 22 * u, 14 * u));
    QPainterPath tail;
    tail.moveTo(56 * u, 45 * u);
    tail.lineTo(66 * u, 38 * u);
    tail.lineTo(66 * u, 52 * u);
    tail.closeSubpath();
    p.drawPath(tail);
    p.setBrush(QColor("#0e3440"));
    p.drawEllipse(QPointF(42 * u, 43.5 * u), 1.8 * u, 1.8 * u);
    p.end();
    return img.save(out);
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 2)
        return 2;
    for (int s : { 86, 108, 128, 172 }) {
        const QString dir = QString("%1/%2x%2").arg(argv[1]).arg(s);
        QDir().mkpath(dir);
        if (!render(s, dir + "/harbour-vncfish.png"))
            return 1;
    }
    return 0;
}
