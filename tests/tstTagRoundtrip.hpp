#pragma once
#include <QObject>

class TagRoundtripTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void raw_data();
    void raw();
    void rewrite_data();
    void rewrite();
    void multiple_data();
    void multiple();
    void rejectInvalid();
    void photo_data();
    void photo();
    void artwork_data();
    void artwork();
    void id3Consent();
    void keepFrames();
    void apeConsent();
    void readOnly();
};
