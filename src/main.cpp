#include <sailfishapp.h>

#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <QScopedPointer>
#include <QtQml>

#include "rfbclient.h"
#include "storage.h"
#include "vncview.h"

int main(int argc, char *argv[])
{
    qmlRegisterType<RfbClient>("harbour.vncviewer", 1, 0, "RfbClient");
    qmlRegisterType<VncView>("harbour.vncviewer", 1, 0, "VncView");

    QScopedPointer<QGuiApplication> app(SailfishApp::application(argc, argv));
    // must match OrganizationName/ApplicationName in the desktop file's [X-Sailjail] section
    app->setOrganizationName(QStringLiteral("harbour-vnc-viewer"));
    app->setApplicationName(QStringLiteral("harbour-vnc-viewer"));

    Storage storage;
    QScopedPointer<QQuickView> view(SailfishApp::createView());
    view->rootContext()->setContextProperty(QStringLiteral("storage"), &storage);
    view->setSource(SailfishApp::pathToMainQml());
    view->show();
    return app->exec();
}
