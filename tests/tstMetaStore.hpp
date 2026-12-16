#pragma once
#include <QObject>

class MetaStoreTests : public QObject
{
    Q_OBJECT
private slots:
    void identity();
    void parallel();
    void failures();
    void quarantine();
    void retention();
    void clear();
    void localRetention();
    void checkpoint();
};
