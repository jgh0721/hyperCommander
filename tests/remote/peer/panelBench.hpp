#pragma once

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/fileJobInteraction.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/remote/panelSessions.hpp"
/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/Components/cmpView.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
/// 외부 라이브러리
#include <fmwidgets/DialogHeader.h>
/// 플랫폼/프레임워크 헤더파일
#include <windows.h>
#include <winioctl.h>
#include <io.h>
#include <QtTest>
#include <QProcess>
#include <set>

namespace hc::remote::test
{
// The other PC: a real receiver on 127.0.0.1 in its own process.
struct PeerPc
{
    QProcess process_;
    bool Start(const QJsonObject& Config)
    {
        const auto Root = QCoreApplication::applicationDirPath();
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert("PATH", Root + "/Libs;" + Env.value("PATH"));
        process_.setProcessEnvironment(Env);
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process_.start(Root + "/hc_remote_10b_tests.exe", {"panel-server"});
        return process_.waitForStarted(5000) && Ask(QJsonDocument(Config).toJson(QJsonDocument::Compact)).startsWith("ready ");
    }
    // The events of this process keep running while the other PC works.
    QByteArray Ask(const QByteArray& Command, int Timeout = 20000)
    {
        process_.write(Command + '\n');
        if (!QTest::qWaitFor([&] { return process_.canReadLine() || process_.state() != QProcess::Running; }, Timeout)) return {};
        return process_.readLine().trimmed();
    }
    int Count(const QByteArray& Operation) { return Ask("count " + Operation).toInt(); }
    ~PeerPc()
    {
        if (process_.state() == QProcess::NotRunning) return;
        process_.write("quit\n");
        if (process_.waitForFinished(8000)) return;
        process_.kill();
        process_.waitForFinished(3000);
    }
};

// Folders of this PC that the other PC shows as its drives.
struct PeerDisk
{
    QTemporaryDir root_;
    QString At(const QString& Path) const { return root_.filePath(Path); }
    bool Folder(const QString& Path) const { return QDir(root_.path()).mkpath(Path); }
    bool File(const QString& Path, const QByteArray& Data) const
    {
        QFile Out(At(Path));
        return Folder(QFileInfo(Path).path()) && Out.open(QIODevice::WriteOnly) && Out.write(Data) == Data.size();
    }
    // A file of this size that takes no real space.
    bool Sized(const QString& Path, qint64 Size) const
    {
        QFile Out(At(Path));
        if (!Folder(QFileInfo(Path).path()) || !Out.open(QIODevice::WriteOnly)) return false;
        DWORD Done = 0;
        DeviceIoControl(reinterpret_cast<HANDLE>(_get_osfhandle(Out.handle())), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Done, nullptr);
        return Out.resize(Size);
    }
    QByteArray Read(const QString& Path) const { QFile In(At(Path)); return In.open(QIODevice::ReadOnly) ? In.readAll() : QByteArray(); }
    // The PC of the design: C, D, E and a mapped network drive.
    QJsonObject Config(const QString& Id, const QString& Name) const
    {
        const auto Drive = [&](const char* Letter, const char* Label, double Free, double Total, int Type = 3, int Delay = 0) {
            Folder(QString(Letter[0]));
            return QJsonObject{{"letter", Letter}, {"folder", At(QString(Letter[0]))}, {"label", QString::fromUtf8(Label)},
                {"type", Type}, {"free", Free}, {"total", Total}, {"delay", Delay}};
        };
        constexpr double G = 1073741824.0;
        return {{"settings", hc::settings::Paths().directory_}, {"id", Id}, {"name", Name},
            {"drives", QJsonArray{Drive("C:", "시스템", 212 * G, 931 * G), Drive("D:", "프로젝트", 812 * G, 1.82 * 1024 * G),
                Drive("E:", "보관", 2.31 * 1024 * G, 3.64 * 1024 * G, 3, 1500), Drive("N:", "공용", -1, -1, 4)}}};
    }
};

// What the user does in the main window: select, run a command, answer its windows.
class PanelUser final : public QObject
{
public:
    PanelUser(QWidget* Main, CommandUiBridge* Bridge) : main_(Main), bridge_(Bridge), jobs_(Bridge->FileJobs())
    {
        connect(&answers_, &QTimer::timeout, this, [this] { answer(); });
        answers_.start(15);
        Remember();
    }
    static CFSModel* Model(CmpPanel* Panel)
    {
        const auto View = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        return View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
    }
    static QStringList Names(CmpPanel* Panel)
    {
        QStringList Result;
        auto* Files = Model(Panel);
        for (int Row = 0; Files && Row < Files->rowCount(); ++Row)
            if (const auto File = Files->GetFileInfo(Files->index(Row, 0)); File && File->Name_ != "..") Result.append(File->Name_);
        return Result;
    }
    // The model keeps the order of the listing. The view sorts.
    static QStringList Sorted(CmpPanel* Panel)
    {
        auto Result = Names(Panel);
        Result.sort();
        return Result;
    }
    static bool Idle(CmpPanel* Panel, const QString& Path)
    {
        const auto* Files = Model(Panel);
        return Files && !Files->property("hc.restorePending").toBool() && !Files->IsLoading() && !Files->IsPageLoading()
            && !Files->HasPlaceholder() && Panel->CurrentPath() == Path;
    }
    // Without Mark a single name only becomes the current row, as after a click.
    static bool Select(CmpPanel* Panel, const QStringList& Wanted, bool Mark = false)
    {
        auto* Files = Model(Panel);
        QStringList Keys;
        for (int Row = 0; Row < Files->rowCount(); ++Row)
            if (const auto File = Files->GetFileInfo(Files->index(Row, 0)); File && File->storageEntry_ && Wanted.contains(File->Name_))
                Keys.append(hc::workspace::SelectionKey(*File->storageEntry_));
        if (Keys.size() != Wanted.size()) { qWarning() << "not listed" << Wanted << Names(Panel); return false; }
        emit Panel->sig_NotifyPanelActivated();
        auto* View = static_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        View->RestoreSelection(Mark || Wanted.size() > 1 ? Keys : QStringList{}, Keys.front());
        View->EnsureKeyboardFocusOnView();
        return true;
    }
    // A path of this PC, or one as the panel shows it for another PC.
    static bool Go(CmpPanel* Panel, const QString& Text)
    {
        const auto At = panel::PcPath(Text);
        Panel->ChangeCurrentPath(Text, {});
        return QTest::qWaitFor([&] { return Idle(Panel, At ? panel::Path(*At) : Text); }, 12000);
    }
    static QModelIndex Row(CmpPanel* Panel, const QString& Name)
    {
        auto* Files = Model(Panel);
        for (int I = 0; Files && I < Files->rowCount(); ++I)
            if (const auto File = Files->GetFileInfo(Files->index(I, 0)); File && File->Name_ == Name) return Files->index(I, 0);
        return {};
    }
    // Enter on a folder or an archive.
    static bool Enter(CmpPanel* Panel, const QString& Name, int Timeout = 12000)
    {
        auto* Files = Model(Panel);
        const auto Old = Files->WorkspaceLocation();
        if (!Select(Panel, {Name})) return false;
        auto* View = static_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        Panel->ReturnOnCurrentTab(View->ViewIndex(Row(Panel, Name)));
        return QTest::qWaitFor([&] { return !Files->IsLoading() && Files->CanUseSnapshot() && Files->WorkspaceLocation() != Old; }, Timeout);
    }
    static QString Current(CmpPanel* Panel)
    {
        auto* View = static_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        auto At = View->CursorIndexForMenu();
        while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(At.model())) At = Proxy->mapToSource(At);
        const auto File = Model(Panel)->GetFileInfo(At);
        return File ? File->Name_ : QString();
    }
    // The scan of a large folder ends after the command returns.
    bool SelectAll(CmpPanel* Panel, int Count)
    {
        emit Panel->sig_NotifyPanelActivated();
        auto* View = static_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        const bool All = Run("hc.selection.all") && QTest::qWaitFor([&] { return View->SelectedSourceIndexes().size() == Count; }, 8000);
        if (!All) qWarning() << "select all" << View->SelectedSourceIndexes().size() << "rows" << Model(Panel)->rowCount()
            << qobject_cast<QMainWindow*>(main_)->statusBar()->currentMessage();
        return All;
    }
    // Commands are off while a panel reads its folder again.
    bool Run(const char* Id)
    {
        return QTest::qWaitFor([&] {
            const auto* Command = bridge_->Action(Id);
            for (auto* Panel : main_->findChildren<CmpPanel*>())
                if (const auto* Files = Model(Panel); Files && Files->IsLoading()) return false;
            return !Command || Command->isEnabled();
        }, 8000) && bridge_->ExecuteCommand(Id);
    }
    // What a drag from this panel carries. The offscreen platform has no drag loop, so the drop is called directly.
    static std::vector<hc::operations::OperationSource> Dragged(CmpPanel* From, const QString& Name)
    {
        auto* Files = Model(From);
        for (int Row = 0; Row < Files->rowCount(); ++Row)
            if (const auto File = Files->GetFileInfo(Files->index(Row, 0)); File && File->Name_ == Name && File->storageEntry_)
                return {{*File->storageEntry_, Files->ProviderFor(*File->storageEntry_), Files->GetRoot()->WriteProvider()}};
        return {};
    }
    void Remember() { for (const auto& Job : jobs_->Scheduler().Snapshots()) known_.insert(Job.id_); }
    // The one job started since the last call.
    std::string Started(int Timeout = 12000)
    {
        std::string Id;
        QTest::qWaitFor([&] {
            for (const auto& Job : jobs_->Scheduler().Snapshots()) if (!known_.contains(Job.id_)) { Id = Job.id_; return true; }
            return false;
        }, Timeout);
        if (Id.empty()) for (auto* Window : QApplication::topLevelWidgets())
            if (auto* Open = qobject_cast<QDialog*>(Window); Open && Open->isVisible()) {
                QStringList Texts;
                for (auto* Label : Open->findChildren<QLabel*>()) if (Label->isVisibleTo(Open)) Texts.append(Label->text());
                qWarning().noquote() << "no job, open window" << Open->objectName() << Texts;
            }
        if (Id.empty()) {
            const auto* Rename = main_->findChild<QLineEdit*>("hc.file.renameEditor");
            qWarning().noquote() << "no job, status" << qobject_cast<QMainWindow*>(main_)->statusBar()->currentMessage()
                << "name editor" << (Rename ? Rename->text() : QString("none"));
        }
        known_.insert(Id);
        return Id;
    }
    hc::operations::JobSnapshot Ended(const std::string& Id, int Timeout = 30000)
    {
        const auto Now = [&] { const auto Job = jobs_->Scheduler().Snapshot(Id); return Job.HasValue() ? Job.Value() : hc::operations::JobSnapshot{}; };
        QTest::qWaitFor([&] { return hc::operations::IsTerminal(Now().state_); }, Timeout);
        return Now();
    }
    // The job ends without a failed or skipped item, and ran where it should.
    bool Done(bool OnPeer = true, int Timeout = 30000)
    {
        const auto Id = Started();
        if (Id.empty()) return false;
        const auto Job = Ended(Id, Timeout);
        const bool Good = Job.state_ == hc::operations::JobState::Completed && !Job.failedItems_ && !Job.skippedItems_ && Job.external_ == OnPeer;
        if (!Good) qWarning() << "job" << int(Job.state_) << "failed" << Job.failedItems_ << "skipped" << Job.skippedItems_
            << "on peer" << Job.external_ << (Job.error_ ? Job.error_->code_.c_str() : "") << Job.metadata_.label_.c_str()
            << (Job.interaction_ ? Job.interaction_->reason_.c_str() : "") << (Job.interaction_ ? Job.interaction_->source_.c_str() : "");
        return Good;
    }

    // Null: leave the window open. Empty: accept what the window proposes.
    QString input_, mask_, pack_, output_;
    std::function<void(QDialog*)> configure_, capture_;
    bool permanent_ = false;
    std::optional<hc::operations::InteractionChoice> choice_;
    QString answer_;
    int accepted_ = 0, asked_ = 0;
    QStringList questions_, windows_;

private:
    void answer()
    {
        if (busy_) return;
        const QScopedValueRollback Busy(busy_, true);
        for (const QPointer<QWidget> Window : QApplication::topLevelWidgets()) {
            auto* Ask = qobject_cast<QDialog*>(Window.data());
            if (!Ask || !Ask->isVisible()) continue;
            const auto Name = Ask->objectName();
            auto* Go = Ask->findChild<QPushButton*>("hc.dialog.accept");
            if ((Name == "hc.dialog.fileOperation" || Name == "hc.archive.extract" || Name == "hc.newFile") && !input_.isNull()) {
                auto* Input = Ask->findChild<QLineEdit*>(Name == "hc.archive.extract" ? "hc.archive.extract.path" : Name == "hc.newFile" ? "hc.newFile.name" : "hc.operation.editor");
                if (Input && !input_.isEmpty() && Input->text() != input_) Input->setText(input_);
                if (configure_) std::exchange(configure_, {})(Ask);
                if (auto* Permanent = Ask->findChild<QRadioButton*>("hc.operation.permanent"); Permanent && permanent_) Permanent->setChecked(true);
                if (!Go || !Go->isEnabled()) { stale(Ask); continue; }
                if (capture_) std::exchange(capture_, {})(Ask);
                windows_ << texts(Ask);
                input_ = QString();
                ++accepted_;
                Go->click();
            } else if (Name == "hc.batchRename" && !mask_.isEmpty()) {
                auto* Input = Ask->findChild<QLineEdit*>("hc.rename.mask");
                if (!Input || !Input->isEnabled()) continue;
                if (Input->text() != mask_) { Input->setText(mask_); continue; }
                if (!Go || !Go->isEnabled()) { stale(Ask); continue; }
                mask_.clear();
                ++accepted_;
                Go->click();
            } else if (Name == "hc.archive.create" && !pack_.isNull()) {
                if (!output_.isEmpty()) Ask->findChild<QLineEdit*>("hc.archive.create.path")->setText(output_);
                if (configure_) std::exchange(configure_, {})(Ask);
                // Pack is the password of the new archive. Empty: none.
                auto* Encrypt = Ask->findChild<QCheckBox*>("hc.archive.create.encrypt");
                if (Encrypt && Encrypt->isEnabled() && pack_.isEmpty()) Encrypt->setChecked(false);
                if (!pack_.isEmpty() && Encrypt && Encrypt->isEnabled() && (!Encrypt->isChecked() || Ask->findChild<QLineEdit*>("hc.archive.create.password")->text().isEmpty())) {
                    Encrypt->setChecked(true);
                    for (const auto* Box : {"hc.archive.create.password", "hc.archive.create.confirm"}) Ask->findChild<QLineEdit*>(Box)->setText(pack_);
                    continue;
                }
                auto* Submit = Ask->findChild<QPushButton*>("hc.archive.create.submit");
                if (!Submit || !Submit->isEnabled()) { stale(Ask); continue; }
                if (capture_) std::exchange(capture_, {})(Ask);
                pack_ = QString();
                ++accepted_;
                Submit->click();
            } else if (Name == "hc.jobs.interaction" && choice_) {
                const auto Job = jobs_->Scheduler().Snapshots();
                for (const auto& One : Job) if (One.interaction_ && One.state_ == hc::operations::JobState::WaitingForUser) {
                    questions_ << texts(Ask);
                    ++asked_;
                    const auto Reply = jobs_->Scheduler().Reply(One.id_, {One.interaction_->id_, *choice_, answer_.toStdString()});
                    if (!Reply.HasValue()) qWarning() << "answer refused" << Reply.Failure().code_.c_str();
                    choice_.reset();
                    break;
                }
            } else if (Ask->isModal()) stale(Ask);
        }
    }
    // A modal window that nobody answers blocks the test. Its text tells why.
    void stale(QDialog* Window)
    {
        if (open_ != Window) { open_ = Window; age_.start(); return; }
        if (age_.elapsed() < 15000) return;
        qWarning().noquote() << "closed the window" << Window->objectName() << texts(Window);
        open_.clear();
        Window->reject();
    }
    static QString texts(QWidget* Window)
    {
        QStringList Result{Window->windowTitle()};
        for (const auto* Header : Window->findChildren<fm::ui::DialogHeader*>()) Result.append(Header->subtitle());
        // Long paths carry break marks for the display.
        for (auto* Label : Window->findChildren<QLabel*>()) if (Label->isVisibleTo(Window) && !Label->text().isEmpty())
            Result.append(Label->text().remove('\n').remove(QChar(0x200B)));
        for (auto* Input : Window->findChildren<QLineEdit*>()) if (Input->isVisibleTo(Window)) Result.append(Input->text());
        return Result.join('\n');
    }
    QPointer<QWidget> main_;
    QPointer<CommandUiBridge> bridge_;
    FileJobUi* jobs_;
    std::set<std::string> known_;
    QTimer answers_;
    QPointer<QDialog> open_;
    QElapsedTimer age_;
    bool busy_ = false;
};
} // namespace hc::remote::test
