#ifndef STORAGE_H
#define STORAGE_H

#include <QDir>
#include <QFile>
#include <QObject>
#include <QSettings>
#include <QStandardPaths>

// Settings in the app's own config directory (allowed by Sailjail), readable only by the user.
// Saved passwords are stored here unencrypted, so the UI makes saving them optional.
class Storage : public QObject
{
    Q_OBJECT

public:
    explicit Storage(QObject *parent = nullptr)
        : QObject(parent),
          m_dir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)),
          m_settings(m_dir + QStringLiteral("/settings.ini"), QSettings::IniFormat)
    {
        QDir().mkpath(m_dir);
        // keep others out of the directory: the settings file starts with default permissions
        QFile::setPermissions(m_dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    Q_INVOKABLE QVariant value(const QString &key, const QVariant &fallback = QVariant()) const
    {
        return m_settings.value(key, fallback);
    }

    Q_INVOKABLE void setValue(const QString &key, const QVariant &value)
    {
        m_settings.setValue(key, value);
        m_settings.sync();
        QFile::setPermissions(m_settings.fileName(), QFile::ReadOwner | QFile::WriteOwner);
    }

private:
    QString m_dir;
    QSettings m_settings;
};

#endif
