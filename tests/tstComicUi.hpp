#pragma once
#include <QObject>
class ComicUiTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void settingsPage();
    void rulesDialog();
    void settingsRoundTrip();
    void fieldsCompose();
    void probeTellsBooks();
    void probeCost();
    void sessionGuesses();
    void sessionKeepsEdits();
    void sessionSavesAndReloads();
    void sessionReportsFailure();
    void formEdits();
    void formSeveral();
    void sessionPages();
    void sessionDocument();
    void noticeMessages();
    void barForSeveral();
    void volumeTable();
    void pageTable();
    void xmlLines();
    void coverIsNewPage();
};
