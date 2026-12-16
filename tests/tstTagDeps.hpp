#pragma once

#include <QObject>

class TagDepsTests : public QObject
{
    Q_OBJECT
private slots:
    void versionsAndLifetime();
    void notices();
};
