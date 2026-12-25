#pragma once
#include <QObject>

class RecycleBinTests : public QObject
{
    Q_OBJECT
private slots:
    void info();
    void locate();
    void unique();
    void listing();
    void restore();
    void permissions();
    void ownPermissions();
    void killed_data();
    void killed();
    void conflict_data();
    void conflict();
    void ask();
    void take_data();
    void take();
    void otherDrive();
    void purge();
    void empty();
    void chosen();
    void handedOver();
    void shared();
    void scale();
};
