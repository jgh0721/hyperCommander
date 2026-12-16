#pragma once
#include <QObject>

class TagSettingsTests : public QObject
{
    Q_OBJECT
private slots:
    void translation();
    void credentials();
    void draftAndRestart();
    void invalidRanges();
    void newerVersion();
    void disabledCommand();
    void malformedAndLegacy();
    void cacheUsage();
    void artworkPolicy();
    void verifyNow();
};
