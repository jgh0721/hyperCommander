#pragma once
#include <QObject>
class ComicBatchTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void namesMakeWorks();
    void foldersAreRead();
    void menuCountsBooks();
    void certainWorksArePicked();
    void planTellsEveryFile();
    void onlyWantedFilesAreSaved();
    void stopAndGoOn();
    void failuresCanBeTriedAgain();
    void rarBecomesCbz();
    void windowAndDialogs();
};
