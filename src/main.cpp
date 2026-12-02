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
    qmlRegisterType<RfbClient>("harbour.vncfish", 1, 0, "RfbClient");
    qmlRegisterType<VncView>("harbour.vncfish", 1, 0, "VncView");

    QScopedPointer<QGuiApplication> app(SailfishApp::application(argc, argv));
    // must match OrganizationName/ApplicationName in the desktop file's [X-Sailjail] section
    app->setOrganizationName(QStringLiteral("io.github.jussirantala"));
    app->setApplicationName(QStringLiteral("harbour-vncfish"));

    Storage storage;
    QScopedPointer<QQuickView> view(SailfishApp::createView());
    view->rootContext()->setContextProperty(QStringLiteral("storage"), &storage);
    view->setSource(SailfishApp::pathToMainQml());
    view->show();
    return app->exec();
}
