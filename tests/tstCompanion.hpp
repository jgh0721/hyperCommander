#pragma once
#include <QObject>

class CompanionTests : public QObject
{
    Q_OBJECT
private slots:
    void matching();
    void manifest();
    void rename();
    void execute_data();
    void execute();
};
