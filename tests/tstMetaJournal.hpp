#pragma once
#include <QObject>
class MetaJournalTests : public QObject
{
    Q_OBJECT
private slots:
    void recovery();
    void reverse();
    void ruleRestart();
    void unavailable();
    void ranges();
};
