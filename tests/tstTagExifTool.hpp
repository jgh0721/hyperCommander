#pragma once
#include <QObject>

class TagExifToolTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void missing();
    void protocol();
    void roundtrip_data();
    void roundtrip();
};
