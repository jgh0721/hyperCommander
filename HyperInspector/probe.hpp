#pragma once
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QWidget>

namespace hc::inspector
{
    QJsonArray Methods(QObject* Object);
    QJsonObject ResourcePage(const QJsonObject& Request);

    // The caller owns this registration. A viewer releases it before unloading.
    QObject* Install(QObject* Owner, QWidget* ViewerRoot = nullptr);
}
