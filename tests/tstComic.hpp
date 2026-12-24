#pragma once
#include <QObject>
#include <QString>

class ComicTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void infoKeepsUnknown();
    void infoEdit();
    void infoFailures();
    void infoPages();
    void infoValidation();
    void infoValues();
    void nameRules_data();
    void nameRules();
    void nameOfFiles();
    void coverName();
    void readKinds();
    void archiveSave_data();
    void archiveSave();
    void folderSave();
    void encryptedArchive();
    void busyArchive();
    void rarSidecar();
    void staleBook();
    void saveJob();
    void cancelledJob();
    void historyExpires();
private:
    QString root_;
};
