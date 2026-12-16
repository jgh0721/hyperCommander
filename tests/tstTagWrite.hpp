#pragma once
#include <QObject>

class TagWriteTests : public QObject
{
    Q_OBJECT
private slots:
    void admission();
    void policy();
    void audio();
    void recovery();
    void loopRecovery();
    void photo();
    void video();
    void held();
    void network();
    void disconnect_data();
    void disconnect();
    void crash_data();
    void crash();
};
