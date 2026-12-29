#pragma once
#include "updateProtocol.hpp"
#include "HyperSearch/runtime/updateCoordinator.hpp"
#include <QDialog>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <stop_token>

class QWidget;
class QNetworkAccessManager;
class QNetworkReply;
class QLabel;
class QProgressBar;
namespace hc::update {
class UpdateControllerTest;
/// Before HyperCompare runs: makes the ROOT copies of the carried files current, asking to
/// run the updater elevated when the installation folder is not writable. Returns true when
/// Program can be launched, otherwise tells the user why and returns false.
bool PrepareRootFiles(const QString& Program, QWidget* Parent);
/// Update progress in the product dialog frame: header band, message and bar, footer band with Cancel.
/// It keeps the QProgressDialog names the controller calls; Cancel, Esc and the close box all cancel.
class UpdateProgressDialog final : public QDialog {
public:
    UpdateProgressDialog(const QString& Label, QWidget* Parent);
    void setLabelText(const QString& Text);
    void setRange(int Minimum, int Maximum);
    void setValue(int Value);
    void SetDownloadProgress(const QString& FileName, std::uint64_t Received, std::uint64_t Total);
    bool wasCanceled() const { return canceled_; }
    void reject() override;
    std::function<void()> Canceled;
protected:
    void showEvent(QShowEvent* Event) override;
private:
    QLabel* label_ = nullptr;
    QLabel* file_ = nullptr;
    QLabel* amount_ = nullptr;
    QLabel* percent_ = nullptr;
    QProgressBar* bar_ = nullptr;
    bool canceled_ = false;
};
class UpdateController final : public QObject {
public:
    UpdateController(QWidget* Window, std::function<bool()> CanRestart);
    ~UpdateController() override;
    void Check();
    static UpdateController* Attach(QWidget* Window,std::function<bool()> CanRestart);
    std::function<bool()> preparePeers_;
    std::function<bool()> stopBroker_;
    std::function<void(bool)> suspendAutomation_;
    bool RestartRequested() const { return restartRequested_; }
    bool LaunchPending();
    void CancelRestart();
private:
    friend class UpdateControllerTest;
    struct Result { Manifest release_; QString error_, transaction_; };
    void check(bool Automatic);
    void checkAutomatically();
    void offer();
    void download();
    void restore();
    void cancel();
    void fail(const QString& Error);
    void showProgress(const QString& Text);
    void fetch(const QString& Url, const QString& Destination, std::uint64_t Limit, std::function<void()> Done, int Redirects = 0);
    void fetchArchive(const QString& Origin, const QString& Url, const QString& Partial, std::uint64_t Limit, std::function<void()> Done, int Redirects = 0, int Attempt = 0);
    void run(std::function<Result(std::stop_token)> Work, std::function<void(Result)> Done);
    QPointer<QWidget> window_;
    std::function<bool()> canRestart_;
    bool restoreIndexService_ = false;
    QNetworkAccessManager* network_;
    QPointer<QNetworkReply> reply_;
    QPointer<UpdateProgressDialog> progress_;
    QString root_, tx_;
    hc::search::UpdateCoordinator search_;
    std::string currentVersion_;
    Manifest release_;
    std::stop_source stop_;
    bool busy_ = false, automatic_ = false, ready_ = false, restartRequested_ = false;
    qint64 transferStarted_ = 0;
};
}
