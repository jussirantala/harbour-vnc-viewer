#include "vncview.h"
#include "rfbclient.h"

#include <QQuickWindow>
#include <QSGSimpleTextureNode>

namespace {

// owns its texture regardless of Qt version specifics
class TextureNode : public QSGSimpleTextureNode
{
public:
    ~TextureNode() override { delete texture(); }
    void replaceTexture(QSGTexture *t)
    {
        QSGTexture *old = texture();
        setTexture(t);
        delete old;
    }
};

} // namespace

VncView::VncView(QQuickItem *parent) : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
}

void VncView::setClient(RfbClient *client)
{
    if (client == m_client)
        return;
    if (m_client)
        m_client->disconnect(this);
    m_client = client;
    if (m_client) {
        connect(m_client, &RfbClient::framebufferUpdated, this, &VncView::markDirty);
        connect(m_client, &RfbClient::framebufferSizeChanged, this, &VncView::markDirty);
    }
    markDirty();
    emit clientChanged();
}

void VncView::markDirty()
{
    m_dirty = true;
    update();
}

void VncView::geometryChanged(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChanged(newGeometry, oldGeometry);
    update();
}

QSGNode *VncView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    TextureNode *node = static_cast<TextureNode *>(oldNode);
    if (!m_client || width() <= 0 || height() <= 0) {
        delete node;
        return nullptr;
    }
    if (!node || m_dirty) {
        const QImage img = m_client->framebuffer(); // shallow copy; the decoder detaches on write
        if (img.isNull()) {
            delete node;
            return nullptr;
        }
        QSGTexture *tex = window()->createTextureFromImage(img);
        if (!node) {
            node = new TextureNode;
            node->setTexture(tex);
        } else {
            node->replaceTexture(tex);
        }
        node->setFiltering(QSGTexture::Linear);
        m_dirty = false;
    }
    node->setRect(boundingRect());
    return node;
}
