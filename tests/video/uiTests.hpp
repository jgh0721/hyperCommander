#pragma once
#include <QtTest>
class VideoUiTests : public QObject
{
    Q_OBJECT
  private slots:
    void initTestCase();
    void player_data();
    void player();
    void keys_data();
    void keys();
    void menus();
    void audioContract();
    void audioDevice();
    void bufferColors();
    void actions();
    void translation_data();
    void translation();
    void viewport();
    void timeline();
    void awayBackground();
    void clockInk_data();
    void clockInk();
    void seekDivider();
    void overlayHitTest_data();
    void overlayHitTest();
    void pipOsd_data();
    void pipOsd();
    void pipOutline();
    void pip();
    void pipMove_data();
    void pipMove();
    void pipCaptureLost_data();
    void pipCaptureLost();
    void settings();
    void speed();
    void cpuNotice();
    void soundNotice();
    void noticeWindow();
    void trackToolTips();
    void noticeScreens();
    void states();
    void lowPanel();
    void chapters();
    void fullscreen();
    void liveStyle_data();
    void liveStyle();
};
