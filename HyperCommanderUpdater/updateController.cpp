#include "stdafx.h"
#include "updateController.hpp"

#include "updateArchive.hpp"
#include "updateMessages.hpp"
#include "updatePromotion.hpp"
#include "updateIndexService.hpp"
#include "updateTransaction.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/settings/updateSettings.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "UniqueLibs/ui/childProcess.hpp"
#include "UniqueLibs/solTypeDefs_Ver.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QLabel>
#include <QLocale>
#include <QLoggingCategory>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>
#include <shellapi.h>

namespace hc::update {
namespace {
Path Native(const QString& Value) { return Path(Value.toStdWString()); }
QString Text(std::string_view Value) { return QString::fromUtf8(Value.data(), qsizetype(Value.size())); }
void Require(bool Value, const char* Error) { if (!Value) throw std::runtime_error(Error); }
QJsonObject Options() { return hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["update"].toObject(); }
bool SaveOption(const QString& Name, const QJsonValue& Value) {
    auto& Settings = hc::settings::AppSettings(); if (Settings.Editing() || !Settings.Writable()) return false;
    auto General = Settings.Read(hc::settings::Section::General).toObject(); auto Update = General["update"].toObject(); Update[Name] = Value; General["update"] = Update;
    const auto Previous = Settings.Object();
    if (Settings.Put(hc::settings::Section::General, General) && Settings.Commit()) return true;
    Settings.Replace(Previous); return false;
}
bool AllowedUrl(const QUrl& Url) {
    if (Url.scheme() != "https" || !Url.userInfo().isEmpty() || !Url.fragment().isEmpty() || (Url.port() != -1 && Url.port() != 443)) return false;
    if (Url.host() == "release-assets.githubusercontent.com") return Url.path().startsWith("/github-production-release-asset/");
    if (Url.host() != "github.com" || Url.hasQuery()) return false;
    static const QRegularExpression Path("^/jgh0721/hyperCommander/releases/(latest/download/update-manifest[.](json|cat)|download/v[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+/(update-manifest[.](json|cat)|HyperCommander-[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+-windows-x64-portable[.]zip))$");
    return Path.match(Url.path()).hasMatch();
}
void Eligible(const Manifest& Release, std::string_view Version) {
    const auto Current = ParseVersion(Version);
    Require(ParseVersion(Release.version_) > Current && Current >= ParseVersion(Release.minimum_), "update-version-order");
}
Q_LOGGING_CATEGORY(promoteLog, "hc.update.promote")
// Set once a promotion in this process found every ROOT copy current.
std::atomic<bool> RootFilesCurrent = false;
PromotionResult Promote(const Path& Root) {
    auto Result = PromoteRootFiles(Root);
    if (Result.status_ == PromotionStatus::Done) {
        RootFilesCurrent = true;
        for (const auto& Name : Result.promoted_) qCInfo(promoteLog) << "copied to the installation root:" << Text(Name);
        // After the health check the carried copies are read by nothing; an update still awaiting
        // its check keeps them until the next promotion.
        const auto Retired = RetireCarriers(Root);
        for (const auto& Name : Retired.removed_) qCInfo(promoteLog) << "removed the carried copy:" << Text(Name);
        if (!Retired.error_.empty()) qCWarning(promoteLog) << "carried copies kept:" << Text(Retired.error_);
    } else qCWarning(promoteLog) << PromotionStatusName(Result.status_) << Text(Result.error_);
    return Result;
}
// Runs the installed updater elevated for --promote and waits without blocking the window.
PromotionResult PromoteElevated(const Path& Root, HWND Parent, bool WaitForExit = false) {
    PromotionResult Result{PromotionStatus::Failed};
    const auto Helper = Root / L"HyperCommanderUpdater.exe";
    try { VerifyProductSignature(Helper); } catch (const std::exception& Error) { Result.error_ = Error.what(); return Result; }
    // A trailing backslash (drive root) must not escape the closing quote.
    auto Folder = Root.wstring(); if (Folder.ends_with(L'\\')) Folder += L'\\';
    const auto Parameters = L"--promote \"" + Folder + L"\"";
    SHELLEXECUTEINFOW Info{sizeof(Info)}; Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    Info.hwnd = Parent; Info.lpVerb = L"runas";
    Info.lpFile = Helper.c_str(); Info.lpParameters = Parameters.c_str(); Info.lpDirectory = Root.c_str(); Info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&Info) || !Info.hProcess) {
        Result.win32_ = GetLastError(); Result.error_ = Result.win32_ == ERROR_CANCELLED ? "update-promote-elevation-cancelled" : "update-promote-elevation"; return Result;
    }
    const auto Close = qScopeGuard([&] { CloseHandle(Info.hProcess); });
    if (WaitForExit) {
        if (WaitForSingleObject(Info.hProcess, INFINITE) != WAIT_OBJECT_0) {
            Result.error_ = "update-promote-elevation-wait"; return Result;
        }
    } else {
        QEventLoop Loop; QTimer Poll; QElapsedTimer Elapsed; Elapsed.start();
        QObject::connect(&Poll, &QTimer::timeout, &Loop, [&] {
            if (WaitForSingleObject(Info.hProcess, 0) != WAIT_TIMEOUT || Elapsed.elapsed() >= 120000) Loop.quit();
        });
        Poll.start(50); Loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    DWORD Code = STILL_ACTIVE;
    if (!GetExitCodeProcess(Info.hProcess, &Code) || Code == STILL_ACTIVE) { Result.error_ = "update-promote-elevation-timeout"; return Result; }
    if (Code == 0) { Result.status_ = PromotionStatus::Done; return Result; }
    if (Code >= 11 && Code <= 14) Result.status_ = PromotionStatus(Code - 10);
    Result.error_ = "update-promote-elevated: exit=" + std::to_string(Code);
    return Result;
}

// Waits for blocking service control work without freezing the window.
PromotionResult RunResponsive(std::function<PromotionResult()> Work)
{
    QFutureWatcher<PromotionResult> Watcher;
    QEventLoop Loop;
    QObject::connect(&Watcher, &QFutureWatcher<PromotionResult>::finished, &Loop, &QEventLoop::quit);
    Watcher.setFuture(QtConcurrent::run(std::move(Work)));
    if (!Watcher.isFinished()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
    return Watcher.result();
}

PromotionResult PrepareIndexer(const Path& Root, QWidget* Window, PromotionResult Result)
{
    if (Result.error_ == "update-index-user-running") {
        hc::index::IndexClient Client(hc::index::UserPipeName());
        if (Client.Request(hc::index::Message::Shutdown)) return Promote(Root);
        return Result;
    }
    // 위험 동의로 등록한 쓰기 가능 설치: 일반 권한으로 128 정지 → 일반 파일 교체 → 재시작.
    if (Result.error_ == "update-index-service-stop")
        return RunResponsive([Root] { return UpdateStoppedIndexService(Root, [Root] { return Promote(Root); }); });
    if (Result.error_ != "update-index-service-elevation") return Result;
    if (hc::ui::MessageDialog::question(Window, QObject::tr("파일 색인기 업데이트"),
        QObject::tr("색인 서비스의 새 버전이 준비되었습니다. 서비스를 잠시 중지하고 관리자 권한으로 설치하시겠습니까?")) != QMessageBox::Yes)
        return Result;
    const HWND Parent = Window ? HWND(Window->window()->winId()) : nullptr;
    return RunResponsive([Root, Parent] {
        return UpdateStoppedIndexService(Root, [&] { return PromoteElevated(Root, Parent, true); });
    });
}
}
bool PrepareRootFiles(const QString& Program, QWidget* Parent) {
    if (RootFilesCurrent && QFileInfo::exists(Program)) return true;
    const auto Root = InstallRoot(Native(QCoreApplication::applicationDirPath()));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto Result = Promote(Root);
    QApplication::restoreOverrideCursor();
    Result = PrepareIndexer(Root, Parent, std::move(Result));
    if (Result.status_ == PromotionStatus::Failed && Result.win32_ == ERROR_ACCESS_DENIED
        && hc::ui::MessageDialog::question(Parent, QObject::tr("HyperCompare"), QObject::tr("설치 폴더에 쓸 권한이 없어 HyperCompare를 설치 폴더로 옮기지 못했습니다.\n"
            "관리자 권한으로 HyperCommanderUpdater를 실행해 옮기시겠습니까?")) == QMessageBox::Yes) {
        Result = PromoteElevated(Root, Parent ? HWND(Parent->window()->winId()) : nullptr);
        // The non-elevated check confirms the result and records it for later launches.
        if (Result.status_ == PromotionStatus::Done) Result = Promote(Root);
    }
    if (Result.status_ == PromotionStatus::Done) return true;
    // An existing copy still runs; the next start or update replaces it.
    if (QFileInfo::exists(Program)) { qCWarning(promoteLog) << "running the existing copy"; return true; }
    // The carried copies are removed once installed; without them the files come from a reinstall.
    const bool Carried = std::filesystem::exists(Root / Wide(std::string(layout::RootCarrier) + "/HyperCompare.exe"));
    QString Reason;
    switch (Result.status_) {
    case PromotionStatus::Pending: Reason = QObject::tr("업데이트 설치 확인이 진행 중입니다. 잠시 후 다시 시도하십시오."); break;
    case PromotionStatus::Busy: Reason = QObject::tr("다른 HyperCommander 창이 HyperCompare를 준비하고 있습니다. 잠시 후 다시 시도하십시오."); break;
    case PromotionStatus::Foreign: Reason = Carried
        ? QObject::tr("설치 폴더의 HyperCompare.exe 또는 HyperCompareCli.exe가 제품 파일이 아니어서 바꾸지 않았습니다. "
            "그 파일을 옮긴 뒤 다시 시도하거나 Libs\\RootFiles의 두 파일을 설치 폴더로 복사하십시오.")
        : QObject::tr("설치 폴더의 HyperCompare.exe 또는 HyperCompareCli.exe가 제품 파일이 아니어서 바꾸지 않았습니다. "
            "그 파일을 옮긴 뒤 최신 Portable ZIP으로 다시 설치하십시오."); break;
    default: Reason = (Carried
        ? QObject::tr("HyperCompare를 설치 폴더로 옮기지 못했습니다. Libs\\RootFiles의 HyperCompare.exe와 HyperCompareCli.exe를 설치 폴더로 복사하십시오.")
        : QObject::tr("설치 폴더에 HyperCompare.exe 또는 HyperCompareCli.exe가 없습니다. 최신 Portable ZIP으로 다시 설치하십시오."))
        + QStringLiteral("\n\n") + Text(Result.error_); break;
    }
    hc::ui::MessageDialog::warning(Parent, QObject::tr("HyperCompare"), Reason);
    return false;
}
UpdateController* UpdateController::Attach(QWidget* Window,std::function<bool()> CanRestart)
{
    // Keep the same transfer, health check and periodic timer when the shell closes.
    static QPointer<UpdateController> Current;
    if (!Current) Current=new UpdateController(Window,CanRestart);
    Current->setParent(qApp);
    Current->window_=Window;
    Current->canRestart_=std::move(CanRestart);
    if (auto* Dialog = Current->progress_.data(); Dialog && Dialog->parentWidget() != Window) {
        const auto Geometry = Dialog->saveGeometry();
        const bool Visible = Dialog->isVisible();
        Dialog->setParent(Window,Dialog->windowFlags());
        Dialog->restoreGeometry(Geometry);
        if (Visible) Dialog->show();
    }
    return Current;
}

UpdateController::UpdateController(QWidget* Window, std::function<bool()> CanRestart)
    : QObject(Window), window_(Window), canRestart_(std::move(CanRestart)), network_(new QNetworkAccessManager(this))
    , root_(QDir::fromNativeSeparators(QString::fromStdWString(InstallRoot(Native(QCoreApplication::applicationDirPath())).wstring()))), currentVersion_(nsHC::CLIENT_VERSION) {
    setObjectName("hc.update.controller");
    auto* CheckAction = new QAction(tr("업데이트 확인…"), this); CheckAction->setObjectName("hc.update.check");
    connect(CheckAction, &QAction::triggered, this, &UpdateController::Check);
    if (QStandardPaths::isTestModeEnabled()) return;
    const auto Transaction = qEnvironmentVariable("HC_SEARCH_RESTART_TX");
    qunsetenv("HC_SEARCH_RESTART_TX");
    const auto PromoteOnStartup = [Root = root_] {
        auto Result = Promote(Native(Root));
        // A writable installation's service stopped for the full update starts again after the promotion.
        if (RestartIndexServiceAfterUpdate(Native(Root))) qCInfo(promoteLog) << "restarted the index service after the update";
        return Result;
    };
    const auto StartSearch = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()
        ["startHyperSearch"].toBool(hc::defaults::DefaultValue("general/startHyperSearch").toBool());
    const auto Finish = [this, Transaction, StartSearch](PromotionResult Result) {
        if (Result.error_ == "update-index-user-running" || Result.error_ == "update-index-service-elevation"
            || Result.error_ == "update-index-service-stop") {
            Result = PrepareIndexer(Native(root_), window_, std::move(Result));
            if (Result.status_ == PromotionStatus::Failed) fail(Text(Result.error_));
        }
        if (!Transaction.isEmpty() && Result.status_ == PromotionStatus::Done)
            search_.Consume(root_, Transaction, hc::settings::Paths().directory_);
        // 실행 파일 교체가 끝난 뒤 시작한다. 업데이트 재시작은 위 인계 목록을 따른다.
        if (Transaction.isEmpty() && StartSearch) {
            const auto Program = QDir(root_).filePath("HyperSearch.exe");
            if (QFileInfo(Program).isFile() && !hc::ui::StartChildProcess(Program,
                    {"--background", "--config-dir", hc::settings::Paths().directory_}, root_))
                qCWarning(promoteLog) << "HyperSearch startup failed";
        }
    };
    // 재실행된 HC가 백그라운드 작업 없이 끝나거나 업데이트 재시도 창을 먼저 띄우기 전에 복원한다.
    if (!Transaction.isEmpty()) Finish(RunResponsive(PromoteOnStartup));
    else QTimer::singleShot(1500, this, [this, PromoteOnStartup, Finish] {
        auto* Watcher = new QFutureWatcher<PromotionResult>(this);
        connect(Watcher, &QFutureWatcher<PromotionResult>::finished, this, [Finish, Watcher] {
            Watcher->deleteLater();
            Finish(Watcher->result());
        });
        Watcher->setFuture(QtConcurrent::run(PromoteOnStartup));
    });
    QTimer::singleShot(1500, this, &UpdateController::restore);
    QTimer::singleShot(10000, this, &UpdateController::checkAutomatically);
    auto* Automatic = new QTimer(this); Automatic->setObjectName("hc.update.schedule");
    Automatic->setInterval(60000); connect(Automatic, &QTimer::timeout, this, &UpdateController::checkAutomatically); Automatic->start();
    QTimer::singleShot(60000, this, [this] {
        const auto Root = root_;
        // Trust verification can use the system certificate cache; keep it off
        // the event thread along with inventory hashing.
        auto* Watcher = new QFutureWatcher<void>(this);
        connect(Watcher, &QFutureWatcher<void>::finished, Watcher, &QObject::deleteLater);
        Watcher->setFuture(QtConcurrent::run([Root] {
            // The update stays active on failure. The next check retries it and shows the reason.
            // A copy that was busy at start is retried once the update is final.
            try { AcknowledgeTransaction(Native(Root)); Promote(Native(Root)); }
            catch (const std::exception& Error) {
                try { DurableWrite(Native(Root) / L".update/last-error.json", "{\"error\":" + QuoteJson(std::string("update-health-check-failed: ") + Error.what()) + "}"); } catch (...) {}
            } catch (...) {}
        }));
    });
}
UpdateProgressDialog::UpdateProgressDialog(const QString& Label, QWidget* Parent) : QDialog(Parent)
{
    setObjectName("hc.update.progress"); setWindowTitle(QObject::tr("HyperCommander 업데이트"));
    auto* Layout = new QVBoxLayout(this);
    label_ = new QLabel(Label, this); label_->setWordWrap(true); label_->setTextFormat(Qt::PlainText); Layout->addWidget(label_);
    file_ = new QLabel(this); file_->setObjectName("hc.update.file"); file_->setTextFormat(Qt::PlainText);
    file_->setWordWrap(true); file_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); file_->hide(); Layout->addWidget(file_);
    bar_ = new QProgressBar(this); bar_->setObjectName("hc.update.bar"); bar_->setRange(0, 0); bar_->setTextVisible(false); Layout->addWidget(bar_);
    auto* Details = new QHBoxLayout;
    amount_ = new QLabel(this); amount_->setObjectName("hc.update.amount"); amount_->hide(); Details->addWidget(amount_, 1);
    percent_ = new QLabel(this); percent_->setObjectName("hc.update.percent"); percent_->hide(); Details->addWidget(percent_);
    Layout->addLayout(Details);
    auto* Footer = hc::ui::ApplyDialogFrame(this, {{}, {}, fm::ui::glyph::Refresh});
    auto* Cancel = new QPushButton(QObject::tr("취소"), this); hc::ui::MoveToFooter(Footer, Cancel);
    connect(Cancel, &QPushButton::clicked, this, &UpdateProgressDialog::reject);
    // Override the shared header's preferred width for this compact progress window.
    resize(420, sizeHint().height());
}
void UpdateProgressDialog::setLabelText(const QString& Text) {
    label_->setText(Text); file_->clear(); amount_->clear(); percent_->clear();
    file_->hide(); amount_->hide(); percent_->hide();
}
void UpdateProgressDialog::SetDownloadProgress(const QString& FileName, std::uint64_t Received, std::uint64_t Total) {
    const auto Count = Total ? std::min(Received, Total) : Received;
    file_->setText(FileName); file_->setToolTip(FileName); file_->show();
    const QLocale Locale;
    const auto Bytes = [&](std::uint64_t Value) { return Locale.formattedDataSize(qint64(Value), 1, QLocale::DataSizeIecFormat); };
    amount_->setText(Total ? QObject::tr("%1 / %2").arg(Bytes(Count), Bytes(Total)) : QObject::tr("%1 받음").arg(Bytes(Count)));
    amount_->show();
    if (Total) {
        bar_->setRange(0, 1000); bar_->setValue(int(Count * 1000 / Total));
        percent_->setText(Locale.toString(double(Count) * 100.0 / double(Total), 'f', 1) + '%'); percent_->show();
    } else {
        bar_->setRange(0, 0); percent_->clear(); percent_->hide();
    }
}
void UpdateProgressDialog::setRange(int Minimum, int Maximum) { bar_->setRange(Minimum, Maximum); }
void UpdateProgressDialog::setValue(int Value) { bar_->setValue(Value); }
// Like QProgressDialog::cancel: remember the request, hide, then tell the owner once per showing.
void UpdateProgressDialog::reject() { const bool First = !canceled_; canceled_ = true; hide(); if (First && Canceled) Canceled(); }
void UpdateProgressDialog::showEvent(QShowEvent* Event) { canceled_ = false; QDialog::showEvent(Event); }
UpdateController::~UpdateController() { if (progress_ && !progress_->parent()) delete progress_.data(); stop_.request_stop(); if (reply_) { reply_->disconnect(this); reply_->abort(); } }
void UpdateController::showProgress(const QString& Message) {
    if (!progress_) {
        progress_ = new UpdateProgressDialog({}, window_); progress_->Canceled = [this] { cancel(); };
    }
    progress_->setLabelText(Message); progress_->setRange(0, 0); if (!automatic_ || ready_) progress_->show();
}
void UpdateController::cancel() { stop_.request_stop(); if (reply_) reply_->abort(); }
void UpdateController::fail(const QString& Error) {
    busy_ = false; if (progress_) progress_->hide();
    // Preserve check/download failures as well as native helper failures, so a
    // dismissed dialog still leaves the reason available for diagnosis.
    try { DurableWrite(Native(root_) / L".update/last-error.json", "{\"error\":" + QuoteJson(Error.toUtf8().toStdString()) + "}"); } catch (...) {}
    if (automatic_) return;
    QString Guide;
    try {
        Guide = QString::fromStdWString(Explain(Error.toStdString(), Native(root_), [](const char* Source) {
            return QCoreApplication::translate("UpdateAdvice", Source).toStdWString();
        }));
    } catch (...) {}
    hc::ui::MessageDialog(QMessageBox::Warning, tr("업데이트"), tr("업데이트를 완료하지 못했습니다. 현재 설치 파일은 유지됩니다.\n%1").arg(Guide.isEmpty() ? Error : Guide + "\n\n" + Error), QMessageBox::Ok, window_).exec();
}
void UpdateController::checkAutomatically() {
    if (busy_ || ready_ || hc::settings::AppSettings().Editing() || !hc::settings::AppSettings().Writable()) return;
    if (hc::settings::UpdateCheckDue(Options(), QDateTime::currentDateTimeUtc())) check(true);
}
void UpdateController::Check() {
    automatic_ = false;
    if (busy_) { if (progress_) progress_->show(); return; }
    if (ready_) { offer(); return; } check(false);
}
void UpdateController::run(std::function<Result(std::stop_token)> Work, std::function<void(Result)> Done) {
    busy_ = true; const auto Stop = stop_.get_token(); auto* Watcher = new QFutureWatcher<Result>(this);
    connect(Watcher, &QFutureWatcher<Result>::finished, this, [this, Watcher, Done = std::move(Done)] {
        auto Value = Watcher->result(); Watcher->deleteLater(); busy_ = false;
        if (stop_.stop_requested()) { if (progress_) progress_->hide(); return; }
        if (!Value.error_.isEmpty()) { fail(Value.error_); return; } Done(std::move(Value));
    });
    Watcher->setFuture(QtConcurrent::run([Work = std::move(Work), Stop] {
        try { return Work(Stop); } catch (const std::exception& Error) { return Result{{}, QString::fromUtf8(Error.what())}; }
    }));
}
void UpdateController::fetch(const QString& Address, const QString& Destination, std::uint64_t Limit, std::function<void()> Done, int Redirects) {
    if (stop_.stop_requested()) { busy_ = false; if (progress_) progress_->hide(); return; }
    const QUrl Url(Address);
    if (!AllowedUrl(Url) || Redirects > 5 || QDateTime::currentMSecsSinceEpoch() - transferStarted_ > 1800000) { fail("update-download-url-or-time-limit"); return; }
    auto File = std::make_shared<QSaveFile>(Destination); File->setDirectWriteFallback(false);
    try { CheckPlainPath(Native(Destination)); } catch (const std::exception& Error) { fail(Error.what()); return; }
    if (!File->open(QIODevice::WriteOnly)) { fail(File->errorString()); return; }
    QNetworkRequest Request(Url); Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    Request.setRawHeader("User-Agent", QByteArray("HyperCommander/") + nsHC::CLIENT_VERSION); Request.setRawHeader("Accept-Encoding", "identity"); Request.setTransferTimeout(30000);
    auto* Reply = network_->get(Request); Reply->setReadBufferSize(65536); reply_ = Reply; auto Count = std::make_shared<std::uint64_t>(0); auto Error = std::make_shared<QString>();
    auto* Deadline = new QTimer(Reply); Deadline->setSingleShot(true);
    connect(Deadline, &QTimer::timeout, Reply, &QNetworkReply::abort); Deadline->start(int(1800000 - (QDateTime::currentMSecsSinceEpoch() - transferStarted_)));
    const auto Read = [Reply, File, Count, Error, Limit] {
        const auto Data = Reply->read(65536); if (Data.isEmpty()) return;
        if (std::uint64_t(Data.size()) > Limit - *Count) { *Error = "update-download-size-limit"; Reply->abort(); return; }
        *Count += Data.size();
        const auto Status = Reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (Status == 200 && File->write(Data) != Data.size()) { *Error = "update-download-write"; Reply->abort(); }
    };
    connect(Reply, &QNetworkReply::readyRead, this, [this, Reply, Read, Limit, Count] {
        while (Reply->bytesAvailable() > 0 && Reply->isOpen()) { const auto Before = Reply->bytesAvailable(); Read(); if (Reply->bytesAvailable() >= Before) break; }
        if (progress_ && Limit > 1048576) { progress_->setRange(0, 1000); progress_->setValue(int(*Count * 1000 / Limit)); }
    });
    connect(Reply, &QNetworkReply::finished, this, [this, Reply, File, Count, Error, Limit, Done = std::move(Done), Destination, Redirects, Read] {
        while (Reply->bytesAvailable() > 0 && Reply->isOpen()) { const auto Before = Reply->bytesAvailable(); Read(); if (Reply->bytesAvailable() >= Before) break; }
        Reply->deleteLater(); if (reply_ == Reply) reply_.clear();
        if (stop_.stop_requested()) { busy_ = false; if (progress_) progress_->hide(); return; }
        const auto Status = Reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (Status >= 300 && Status <= 399 && Error->isEmpty()) {
            const auto Next = Reply->url().resolved(Reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl()); File->cancelWriting();
            fetch(Next.toString(QUrl::FullyEncoded), Destination, Limit, Done, Redirects + 1); return;
        }
        const auto Declared = Reply->header(QNetworkRequest::ContentLengthHeader);
        if (!Error->isEmpty() || Reply->error() != QNetworkReply::NoError || Status != 200 || *Count == 0
            || (Declared.isValid() && Declared.toULongLong() != *Count) || !File->commit()) { fail(Error->isEmpty() ? "update-download-incomplete" : *Error); return; }
        Done();
    });
}
// The Portable ZIP goes to a partial file kept across attempts. An interrupted transfer
// resumes with a Range request, and each attempt that made progress gets a new time limit.
void UpdateController::fetchArchive(const QString& Origin, const QString& Address, const QString& Partial, std::uint64_t Limit, std::function<void()> Done, int Redirects, int Attempt) {
    if (stop_.stop_requested()) { busy_ = false; if (progress_) progress_->hide(); return; }
    const QUrl Url(Address);
    if (!AllowedUrl(Url) || Redirects > 5 || QDateTime::currentMSecsSinceEpoch() - transferStarted_ > 1800000) { fail("update-download-url-or-time-limit"); return; }
    auto File = std::make_shared<QFile>(Partial);
    try { CheckPlainPath(Native(Partial)); } catch (const std::exception& Error) { fail(Error.what()); return; }
    if (!File->open(QIODevice::ReadWrite)) { fail("update-download-write: " + File->errorString()); return; }
    auto Base = std::make_shared<std::uint64_t>(std::uint64_t(File->size()));
    if (*Base > Limit) { File->resize(0); *Base = 0; }
    const auto FileName = QUrl(Origin).fileName();
    if (progress_) progress_->SetDownloadProgress(FileName, *Base, Limit);
    if (*Base == Limit) { File->close(); Done(); return; }
    File->seek(qint64(*Base));
    QNetworkRequest Request(Url); Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    Request.setRawHeader("User-Agent", QByteArray("HyperCommander/") + nsHC::CLIENT_VERSION); Request.setRawHeader("Accept-Encoding", "identity"); Request.setTransferTimeout(30000);
    if (*Base) Request.setRawHeader("Range", "bytes=" + QByteArray::number(qulonglong(*Base)) + "-");
    auto* Reply = network_->get(Request); Reply->setReadBufferSize(65536); reply_ = Reply;
    auto Count = std::make_shared<std::uint64_t>(0); auto Error = std::make_shared<QString>(); auto Checked = std::make_shared<bool>(false);
    auto* Deadline = new QTimer(Reply); Deadline->setSingleShot(true);
    connect(Deadline, &QTimer::timeout, Reply, &QNetworkReply::abort); Deadline->start(int(1800000 - (QDateTime::currentMSecsSinceEpoch() - transferStarted_)));
    const auto Read = [Reply, File, Base, Count, Error, Checked, Limit] {
        const auto Data = Reply->read(65536); if (Data.isEmpty()) return;
        // Redirect and error bodies are read and discarded.
        const auto Status = Reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); if (Status != 200 && Status != 206) return;
        if (!*Checked) {
            *Checked = true;
            // A server that ignores Range sends the whole file again.
            if (Status == 200 && *Base) { if (!File->resize(0) || !File->seek(0)) { *Error = "update-download-write"; Reply->abort(); return; } *Base = 0; }
            const auto Expected = "bytes " + QByteArray::number(qulonglong(*Base)) + "-" + QByteArray::number(qulonglong(Limit - 1)) + "/" + QByteArray::number(qulonglong(Limit));
            if (Status == 206 && Reply->rawHeader("Content-Range") != Expected) { *Error = "update-download-range"; Reply->abort(); return; }
        }
        if (std::uint64_t(Data.size()) > Limit - *Base - *Count) { *Error = "update-download-size-limit"; Reply->abort(); return; }
        *Count += Data.size();
        if (File->write(Data) != Data.size()) { *Error = "update-download-write"; Reply->abort(); }
    };
    connect(Reply, &QNetworkReply::readyRead, this, [this, Reply, Read, Limit, Base, Count, FileName] {
        while (Reply->bytesAvailable() > 0 && Reply->isOpen()) { const auto Before = Reply->bytesAvailable(); Read(); if (Reply->bytesAvailable() >= Before) break; }
        if (progress_) progress_->SetDownloadProgress(FileName, *Base + *Count, Limit);
    });
    connect(Reply, &QNetworkReply::finished, this, [this, Reply, File, Base, Count, Error, Limit, Done = std::move(Done), Origin, Partial, Redirects, Attempt, Read, FileName] {
        while (Reply->bytesAvailable() > 0 && Reply->isOpen()) { const auto Before = Reply->bytesAvailable(); Read(); if (Reply->bytesAvailable() >= Before) break; }
        Reply->deleteLater(); if (reply_ == Reply) reply_.clear();
        const bool Flushed = File->flush(); File->close();
        if (progress_) progress_->SetDownloadProgress(FileName, *Base + *Count, Limit);
        if (stop_.stop_requested()) { busy_ = false; if (progress_) progress_->hide(); return; }
        const auto Status = Reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (Status >= 300 && Status <= 399 && Error->isEmpty()) {
            const auto Next = Reply->url().resolved(Reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
            fetchArchive(Origin, Next.toString(QUrl::FullyEncoded), Partial, Limit, Done, Redirects + 1, Attempt); return;
        }
        if (Error->isEmpty() && Reply->error() == QNetworkReply::NoError && (Status == 200 || Status == 206) && *Base + *Count == Limit && Flushed) { Done(); return; }
        // A range the server no longer matches restarts the file. Otherwise retry only
        // after progress, starting from the original address for a fresh signed URL.
        const bool Restart = *Error == "update-download-range" || Status == 416;
        if (Restart) QFile::remove(Partial);
        if ((Restart || (Error->isEmpty() && *Count > 0)) && Attempt < 20) {
            transferStarted_ = QDateTime::currentMSecsSinceEpoch(); fetchArchive(Origin, Origin, Partial, Limit, Done, 0, Attempt + 1); return;
        }
        fail(Error->isEmpty() ? "update-download-incomplete" : *Error);
    });
}
void UpdateController::check(bool Automatic) {
    automatic_ = Automatic; stop_ = std::stop_source{}; ready_ = false; showProgress(tr("새 버전과 서명을 확인하고 있습니다…"));
    SaveOption("lastAttemptUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    const auto Root = root_; const auto Current = currentVersion_; const auto Previous = tx_;
    const auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces); tx_ = QDir(Root).filePath(".update/" + Id); const auto Tx = tx_;
    run([Root, Tx, Previous, Current](std::stop_token) {
        CheckInstallRoot(Native(Root));
        // An applied update stays active until its health check passes. Retry it here so
        // a failure at startup does not block every later check without a reason.
        if (std::filesystem::exists(Native(Root) / L".update/active.json")) {
            try { AcknowledgeTransaction(Native(Root)); }
            catch (const std::exception& Error) { throw std::runtime_error(std::string("update-health-check-failed: ") + Error.what()); }
            Promote(Native(Root));
        }
        Require(StartupAllowed(Native(Root)) && !std::filesystem::exists(Native(Root) / L".update/active.json"), "update-recovery-or-health-check-pending");
        const auto Inventory = ParseInventory(ReadBounded(Native(Root) / L"product-inventory.json", 1048576));
        Require(Inventory.version_ == Current, "update-installed-version"); VerifyProductSignature(Native(Root) / L"HyperCommanderUpdater.exe");
        // Earlier checks, cancellations and failed downloads leave unapplied transactions.
        try { PruneTransactions(Native(Root), Native(Previous), std::chrono::hours(1)); } catch (const std::exception&) {}
        // Protected folders such as Program Files cannot hold the transaction.
        CheckPlainPath(Native(Tx)); std::error_code Failure; std::filesystem::create_directories(Native(Tx), Failure);
        if (Failure) throw std::runtime_error("update-root-not-writable: " + Utf8(Native(Root).make_preferred().wstring()));
        return Result{};
    }, [this](Result) {
        busy_ = true; transferStarted_ = QDateTime::currentMSecsSinceEpoch();
        fetch("https://github.com/jgh0721/hyperCommander/releases/latest/download/update-manifest.json", QDir(tx_).filePath("update-manifest.json"), 262144, [this] {
            fetch("https://github.com/jgh0721/hyperCommander/releases/latest/download/update-manifest.cat", QDir(tx_).filePath("update-manifest.cat"), 1048576, [this] {
                const auto Tx = tx_;
                run([Tx](std::stop_token) { return Result{ParseManifest(AuthenticateManifest(Native(Tx) / L"update-manifest.cat", Native(Tx) / L"update-manifest.json")), {}}; }, [this](Result Value) {
                    release_ = std::move(Value.release_); if (progress_) progress_->hide();
                    const auto Current = ParseVersion(currentVersion_), Version = ParseVersion(release_.version_);
                    if (Version <= Current) { if (!automatic_) hc::ui::MessageDialog(QMessageBox::Information, tr("업데이트"), tr("현재 버전 %1이 최신 버전입니다.").arg(nsHC::CLIENT_VERSION), QMessageBox::Ok, window_).exec(); return; }
                    if (Current < ParseVersion(release_.minimum_)) { fail(tr("이 버전에서는 Portable ZIP을 직접 설치해야 합니다.")); return; }
                    if (automatic_ && Options()["skippedVersion"].toString() == Text(release_.version_)) return; offer();
                });
            });
        });
    });
}
void UpdateController::offer() {
    hc::ui::MessageDialog Box(QMessageBox::Information, tr("HyperCommander 업데이트"), ready_ ? tr("버전 %1의 검증과 설치 준비가 완료되었습니다.<br/>다른 HyperCommander·편집기·플러그인 창을 닫은 뒤 ‘업데이트 후 재시작’을 누르면 적용됩니다.").arg(Text(release_.version_))
        : tr("새 버전 %1을 사용할 수 있습니다.<br/>현재 버전: %2<br/>다운로드 크기: %3 MiB<br/><a href=\"%4\">변경 사항 보기</a>").arg(Text(release_.version_), nsHC::CLIENT_VERSION).arg(release_.zipBytes_ / 1048576).arg(Text(release_.notes_)), QMessageBox::NoButton, window_);
    Box.setTextFormat(Qt::RichText); Box.setTextInteractionFlags(Qt::TextBrowserInteraction);
    auto* Accept = Box.addButton(ready_ ? tr("업데이트 후 재시작") : tr("다운로드"), QMessageBox::AcceptRole);
    auto* Skip = ready_ ? nullptr : Box.addButton(tr("이 버전 건너뛰기"), QMessageBox::RejectRole); Box.addButton(tr("나중에"), QMessageBox::RejectRole); Box.exec();
    if (Box.clickedButton() == Accept) {
        automatic_ = false;
        if (!ready_) { download(); return; }
        const auto Root = Native(root_);
        bool ServiceStopped = false;
        if (preparePeers_ && !preparePeers_()) return;
        if (suspendAutomation_) suspendAutomation_(true);
        // A refused update must not leave the writable installation's service stopped.
        const auto RestartService = [&] {
            search_.Restore();
            if (suspendAutomation_) suspendAutomation_(false);
            if (ServiceStopped) RunResponsive([Root] { RestartIndexServiceAfterUpdate(Root); return PromotionResult{}; });
            ServiceStopped = false;
        };
        try {
            const bool Ready = canRestart_();
            if (Ready) {
                const auto Search = RunResponsive([this] {
                    try { if (search_.Stop(root_)) return PromotionResult{}; }
                    catch (const std::exception& Error) { qCWarning(promoteLog) << Error.what(); }
                    return PromotionResult{PromotionStatus::Failed};
                });
                Require(Search.status_ == PromotionStatus::Done, "update-close-product-processes");
                // The user pipe belongs to this profile and installation. Service control is separate.
                hc::index::IndexClient Client(hc::index::UserPipeName());
                if (Client.Request(hc::index::Message::Ping)) {
                    Require(Client.Request(hc::index::Message::Shutdown).has_value(), "update-close-product-processes");
                }
                // The SYSTEM service of a writable installation keeps product DLLs loaded, and the evbridge it
                // launched in this session runs from this installation, so the process check below would always
                // refuse. Stop it with code 128 first (the service ends its bridges before reporting STOPPED);
                // the restarted HC starts it again from the HKCU marker.
                const auto Stopped = RunResponsive([Root] {
                    PromotionResult Outcome;
                    try { if (!StopWritableIndexServiceForUpdate(Root)) Outcome.status_ = PromotionStatus::Pending; }
                    catch (const std::exception& Error) { Outcome = {PromotionStatus::Failed, {}, Error.what()}; }
                    return Outcome;
                });
                if (Stopped.status_ == PromotionStatus::Failed) throw std::runtime_error(Stopped.error_);
                ServiceStopped = Stopped.status_ == PromotionStatus::Done;
            }
            if (!Ready || OtherProductProcesses(Root, 0, ProductProcessCheck::BeforeRestart)) {
                RestartService();
                hc::ui::MessageDialog(QMessageBox::Information, tr("업데이트"), tr("파일 작업·명령 실행을 마치고 다른 HyperCommander·편집기·플러그인 창을 닫으십시오.\n업데이트는 아직 적용되지 않았습니다. 정보창에서 ‘업데이트 확인’을 다시 선택하십시오."), QMessageBox::Ok, window_).exec(); return;
            }
            if (stopBroker_ && RunResponsive([this] {
                    return PromotionResult{stopBroker_() ? PromotionStatus::Done : PromotionStatus::Failed};
                }).status_ != PromotionStatus::Done) {
                RestartService();
                hc::ui::MessageDialog(QMessageBox::Information, tr("업데이트"),
                    tr("원격 연결 중개자가 종료되지 않아 업데이트를 적용하지 않았습니다. 원격 작업을 마친 후 다시 시도하십시오."),
                    QMessageBox::Ok, window_).exec();
                return;
            }
        } catch (const std::exception& Error) { RestartService(); fail(Error.what()); return; }
        restoreIndexService_ = ServiceStopped;
        restartRequested_ = true;
        // The viewer host retries close after its background work drains. That
        // retry must still reach LaunchPending instead of becoming a normal exit.
        if (!window_) {
            if (LaunchPending()) QCoreApplication::quit();
            else CancelRestart();
        } else if (!window_->close() && window_ && !window_->property("hc.viewer.closePending").toBool()
            && !window_->property("hc.jobs.closePending").toBool()) {
            if (restartRequested_ || restoreIndexService_) CancelRestart();
        }
    } else if (Skip && Box.clickedButton() == Skip) { if (!SaveOption("skippedVersion", Text(release_.version_))) fail(tr("건너뛰기 설정을 저장하지 못했습니다.")); }
}
void UpdateController::download() {
    stop_ = std::stop_source{}; const auto Root = root_, Tx = tx_; const auto Release = release_; const auto Current = currentVersion_;
    showProgress(tr("Portable ZIP을 다운로드하고 있습니다…"));
    progress_->SetDownloadProgress(QUrl(Text(Release.url_)).fileName(), 0, Release.zipBytes_);
    // The partial download is named by the archive hash, so it survives later checks
    // and is never mistaken for another release.
    const auto Partial = QDir(Root).filePath(".update/download/" + Text(Release.zipHash_) + ".part");
    run([Root, Release, Current](std::stop_token) {
        Eligible(Release, Current); CheckInstallRoot(Native(Root));
        const auto Need = Release.zipBytes_ + Release.unpackedBytes_ + 603979776;
        if (std::filesystem::space(Native(Root)).available < Need) throw std::runtime_error("update-disk-space: " + std::to_string((Need + 1048575) / 1048576) + " MiB");
        const auto Downloads = Native(Root) / L".update/download"; CheckPlainPath(Downloads); std::filesystem::create_directories(Downloads);
        const auto Keep = Wide(Release.zipHash_) + L".part";
        for (const auto& Entry : std::filesystem::directory_iterator(Downloads))
            if (Entry.is_regular_file() && Entry.path().extension() == L".part" && Entry.path().filename() != Keep) { CheckPlainPath(Entry.path()); DeleteFileW(Entry.path().c_str()); }
        return Result{};
    }, [this, Root, Tx, Partial, Release](Result) {
        busy_ = true; transferStarted_ = QDateTime::currentMSecsSinceEpoch();
        fetchArchive(Text(Release.url_), Text(Release.url_), Partial, Release.zipBytes_, [this, Root, Tx, Partial, Release] {
            showProgress(tr("ZIP·파일 해시·코드 서명을 검증하고 있습니다…"));
            run([Root, Tx, Partial, Release](std::stop_token Stop) {
                // The completed download becomes this transaction's archive.
                const auto Zip = Native(Tx) / L"portable.zip"; CheckPlainPath(Native(Partial)); CheckPlainPath(Zip);
                Require(MoveFileExW(Native(Partial).c_str(), Zip.c_str(), MOVEFILE_WRITE_THROUGH), "update-archive-move");
                const auto Stage = QDir(Tx).filePath("staging"); CheckPlainPath(Native(Stage)); Require(QDir().mkpath(Stage), "update-staging-directory");
                StageArchive(QDir(Tx).filePath("portable.zip"), Stage, Root, Release, Stop); Require(!Stop.stop_requested(), "update-cancelled");
                VerifyProductSignature(Native(Root) / L"HyperCommanderUpdater.exe"); const auto Helper = Native(Tx) / L"HyperCommanderUpdater.exe";
                Require(CopyFileW((Native(Root) / L"HyperCommanderUpdater.exe").c_str(), Helper.c_str(), TRUE), "update-helper-copy"); VerifyProductSignature(Helper);
                Require(HashFile(Helper) == HashFile(Native(Root) / L"HyperCommanderUpdater.exe"), "update-helper-copy-hash");
                DurableWrite(Native(Root) / L".update/ready.json", "{\"transaction\":" + QuoteJson(Utf8(Native(Tx).filename().wstring())) + "}"); return Result{Release, {}};
            }, [this](Result Value) { release_ = std::move(Value.release_); ready_ = true; if (progress_) progress_->hide(); offer(); });
        });
    });
}
void UpdateController::restore() {
    if (busy_ || ready_) return; const auto Root = root_; const auto Current = currentVersion_;
    if (!QFileInfo::exists(QDir(Root).filePath(".update/ready.json"))) return;
    automatic_ = true; stop_ = std::stop_source{};
    run([Root, Current](std::stop_token Stop) {
        const auto Ready = Native(Root) / L".update/ready.json";
        const auto Name = ParseJson(ReadBounded(Ready, 4096)).At("transaction", Json::Kind::String).text_;
        CheckRelative(Name); Require(Name.size() == 36 && QUuid::fromString(Text(Name)).toString(QUuid::WithoutBraces) == Text(Name)
            && !QUuid::fromString(Text(Name)).isNull(), "update-ready-path");
        const auto Tx = Native(Root) / L".update" / Wide(Name); CheckPlainPath(Tx);
        const auto Release = ParseManifest(AuthenticateManifest(Tx / L"update-manifest.cat", Tx / L"update-manifest.json"));
        // Not newer than this version: the update that installed it (its health check runs a minute after the start
        // and removes the reference) or one a later installation overtook. Nothing to offer and nothing to report.
        // While an applied update awaits its health check the reference stays, so a rollback offers it again.
        if (ParseVersion(Release.version_) <= ParseVersion(Current)) {
            if (!std::filesystem::exists(Native(Root) / L".update/active.json")
                && ParseJson(ReadBounded(Ready, 4096)).At("transaction", Json::Kind::String).text_ == Name) DeleteFileW(Ready.c_str());
            return Result{};
        }
        Eligible(Release, Current);
        VerifyTree(Tx / L"staging", Release, true, Stop); VerifyProductSignature(Tx / L"HyperCommanderUpdater.exe");
        return Result{Release, {}, QString::fromStdWString(Tx.wstring())};
    }, [this, Root](Result Value) {
        if (Value.transaction_.isEmpty()) return;
        tx_ = std::move(Value.transaction_); release_ = std::move(Value.release_); ready_ = true;
        // A normal exit after a blocked restart must not leave the verified
        // update silently waiting for the user to rediscover the check command.
        automatic_ = false; offer();
    });
}
void UpdateController::CancelRestart() {
    restartRequested_ = false;
    search_.Restore();
    if (suspendAutomation_) suspendAutomation_(false);
    if (std::exchange(restoreIndexService_, false))
        RunResponsive([Root = Native(root_)] { RestartIndexServiceAfterUpdate(Root); return PromotionResult{}; });
}

bool UpdateController::LaunchPending() {
    // 지연된 창 닫기에서도 취소·거절·인계 실패 시 기존 HC가 복구한다.
    const auto RestoreSearch = qScopeGuard([this] { if (!restartRequested_) search_.Restore(); });
    try {
        Require(ready_ && restartRequested_ && canRestart_()
            && !OtherProductProcesses(Native(root_), 0, ProductProcessCheck::BeforeRestart), "update-work-still-running");
        const auto Source = Native(root_) / L"HyperCommanderUpdater.exe";
        const auto Helper = Native(tx_) / L"HyperCommanderUpdater.exe";
        // A prepared update can outlive a local product upgrade. Use the
        // installed helper so the shutdown handoff always uses this protocol.
        VerifyProductSignature(Source); VerifyProductSignature(Helper);
        if (HashFile(Source) != HashFile(Helper)) {
            Require(CopyFileW(Source.c_str(), Helper.c_str(), FALSE), "update-helper-copy");
            VerifyProductSignature(Helper); Require(HashFile(Source) == HashFile(Helper), "update-helper-copy-hash");
        }
        const auto Config = hc::settings::Paths(); Require(Config.error_.isEmpty(), "update-config-directory");
        search_.WriteRestart(tx_, Config.directory_, qApp->property("hc.background").toBool());
        FILETIME Created{}, Exit{}, Kernel{}, User{}; Require(GetProcessTimes(GetCurrentProcess(), &Created, &Exit, &Kernel, &User), "update-process-created");
        const auto Stamp = (std::uint64_t(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
        const auto Handoff = QStringLiteral("Local\\HyperCommander.Update.") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto ReadyName = (Handoff + ".ready").toStdWString(), CancelName = (Handoff + ".cancel").toStdWString();
        const auto Ready = CreateEventW(nullptr, TRUE, FALSE, ReadyName.c_str());
        const auto Cancel = CreateEventW(nullptr, TRUE, FALSE, CancelName.c_str());
        bool Accepted = false; HANDLE Process = nullptr;
        const auto Cleanup = qScopeGuard([&] {
            if (!Accepted && Cancel) SetEvent(Cancel);
            if (Process) CloseHandle(Process);
            if (Ready) CloseHandle(Ready);
            if (Cancel) CloseHandle(Cancel);
        });
        Require(Ready && Cancel, "update-handoff-create");
        qint64 Pid = 0;
        Require(QProcess::startDetached(QString::fromStdWString(Helper.wstring()), {"--apply", root_, tx_,
            QString::number(GetCurrentProcessId()), QString::number(Stamp), Handoff}, tx_, &Pid), "update-helper-launch");
        Process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(Pid));
        Require(Process, "update-helper-exited-before-handoff");
        const HANDLE Waits[]{Process, Ready};
        UpdateProgressDialog Waiting(tr("업데이트 도우미가 설치 준비를 확인하고 있습니다…"), window_);
        Waiting.setWindowModality(Qt::WindowModal); Waiting.show();
        QEventLoop Loop; QTimer Poll; QElapsedTimer Elapsed; Elapsed.start(); DWORD Result = WAIT_TIMEOUT;
        connect(&Poll, &QTimer::timeout, &Loop, [&] {
            Result = WaitForMultipleObjects(DWORD(std::size(Waits)), Waits, FALSE, 0);
            if (Result != WAIT_TIMEOUT || Waiting.wasCanceled() || Elapsed.elapsed() >= 45000) Loop.quit();
        });
        Poll.start(25); Loop.exec(); Poll.stop(); Waiting.hide();
        if (Waiting.wasCanceled()) { restartRequested_ = false; return false; }
        if (Result != WAIT_OBJECT_0 + 1) {
            std::string Details = Result == WAIT_TIMEOUT ? "update-helper-handoff-timeout" : "update-helper-exited-before-handoff";
            DWORD ExitCode = 0;
            if (GetExitCodeProcess(Process, &ExitCode) && ExitCode != STILL_ACTIVE)
                Details += ": exit=0x" + QString::number(ExitCode, 16).toStdString();
            try {
                const auto Failure = ParseJson(ReadBounded(Native(root_) / L".update/last-error.json", 32768));
                if (Failure.At("handoff", Json::Kind::String).text_ == Handoff.toUtf8().toStdString())
                    Details += ": " + Failure.At("error", Json::Kind::String).text_;
            } catch (...) {}
            throw std::runtime_error(Details);
        }
        // The responsive wait can dispatch queued work. Recheck shutdown
        // eligibility, allowing only this acknowledged updater process.
        Require(canRestart_() && !OtherProductProcesses(Native(root_), unsigned(Pid), ProductProcessCheck::BeforeRestart), "update-work-still-running");
        search_.HandOff();
        Accepted = true; return true;
    } catch (const std::exception& Error) { restartRequested_ = false; fail(Error.what()); return false; }
}
}
