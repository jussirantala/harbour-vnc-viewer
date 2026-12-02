#ifndef VNCVIEW_H
#define VNCVIEW_H

#include <QPointer>
#include <QQuickItem>

#include "rfbclient.h"

// Draws the remote screen of an RfbClient, scaled to the item's size.
class VncView : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(RfbClient *client READ client WRITE setClient NOTIFY clientChanged)

public:
    explicit VncView(QQuickItem *parent = nullptr);

    RfbClient *client() const { return m_client; }
    void setClient(RfbClient *client);

signals:
    void clientChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    void markDirty();

    QPointer<RfbClient> m_client;
    bool m_dirty = true;
};

#endif
