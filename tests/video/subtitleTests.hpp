#pragma once
#include <QObject>
class SubtitleTests : public QObject
{
    Q_OBJECT
  private slots:
    void encoding_data();
    void encoding();
    void discovery();
    void selection();
    void timing();
    void sami();
    void webVtt();
    void embedded();
    void appearance();
    void assNative_data();
    void assNative();
    void animationSeek();
    void overrideEncoding();
    void bitmap_data();
    void bitmap();
    void vobSub();
    void assFailure_data();
    void assFailure();
    void releaseDuringRead_data();
    void releaseDuringRead();
    void blockedRead();
    void brokenIndex_data();
    void brokenIndex();
    void limits();
    void speed();
    void realtime();
    void motion60();
    void openTime_data();
    void openTime();
    void graphWindow();
    void cacheSeek();
    void staleDirectories();
    void independentReads();
    void fuzz();
};
