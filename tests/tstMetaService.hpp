#pragma once
#include <QObject>

class MetaServiceTests : public QObject
{
    Q_OBJECT
private slots:
    void reuse();
    void unsupported();
    void cancel();
    void quarantine();
};
