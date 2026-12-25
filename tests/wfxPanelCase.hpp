#pragma once

/// UIs
#include "UIs/cmpPanel.hpp"
#include "UIs/Components/cmpView.hpp"

/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/plugins/pluginManifest.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QtWidgets>
#include <QtitanGrid.h>

namespace hc::tests
{
    // 뜬 창의 글자를 적어 두고 정해 둔 단추를 누른다. 모르는 창도 닫아 시험이 멈추지 않게 한다.
    class Responder final : public QObject
    {
    public:
        struct Seen { QString name_, title_, quote_, text_; };
        QHash<QString, QString> buttons_; // 창 이름 → 누를 단추 이름. 빈 글자면 창을 그냥 닫는다.
        QList<Seen> seen_;
        std::function<void(QWidget*)> before_;
        Responder()
        {
            connect(&timer_, &QTimer::timeout, this, [this] { look(); });
            timer_.start(20);
        }
        // 한 시험에서 연결을 둘 열 때 앞의 것이 뒤의 창에 답하지 않게 한다.
        void Stop() { timer_.stop(); }
        int Count(const QString& Name) const { return int(std::count_if(seen_.begin(), seen_.end(), [&](const auto& Item) { return Item.name_ == Name; })); }
        QString AllText() const { QString Text; for (const auto& Item : seen_) Text += Item.title_ + '\n' + Item.quote_ + '\n' + Item.text_ + '\n'; return Text; }
    private:
        void look()
        {
            // 파일을 열 프로그램을 고르는 메뉴도 답이 올 때까지 멈춘다.
            if (auto* Menu = QApplication::activePopupWidget(); Menu && Menu->objectName() == "hc.document.handlerMenu") {
                seen_.append({Menu->objectName(), {}, {}, {}});
                auto* Choice = Menu->findChild<QAction*>(buttons_.value(Menu->objectName()));
                if (buttons_.value(Menu->objectName()).isEmpty() || !Choice) { Menu->close(); return; }
                static_cast<QMenu*>(Menu)->setActiveAction(Choice);
                QKeyEvent Press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(Menu, &Press);
                return;
            }
            for (auto* Widget : QApplication::topLevelWidgets()) {
                auto* Dialog = qobject_cast<QDialog*>(Widget);
                if (!Dialog || !Dialog->isVisible() || !Dialog->isModal() || done_.contains(Dialog)) continue;
                const auto Name = Dialog->objectName();
                // 플러그인을 고르는 창. 시험에는 하나만 등록한다.
                if (auto* Input = qobject_cast<QInputDialog*>(Dialog)) { Input->accept(); return; }
                if (Name == "hc.unixMode" || Name == "hc.wfx.events") continue; // 시험이 직접 다룬다.
                Seen Item{Name, Dialog->windowTitle(), {}, {}};
                for (auto* Label : Dialog->findChildren<QLabel*>()) {
                    if (Label->objectName() == "hc.wfx.quote") Item.quote_ = Label->text();
                    Item.text_ += Label->text() + '\n';
                }
                if (auto* Box = qobject_cast<QMessageBox*>(Dialog)) Item.text_ += Box->text() + '\n' + Box->informativeText();
                seen_.append(Item);
                done_.insert(Dialog);
                connect(Dialog, &QObject::destroyed, this, [this, Dialog] { done_.remove(Dialog); });
                if (before_) before_(Dialog);
                auto* Button = Dialog->findChild<QPushButton*>(buttons_.value(Name));
                if (!buttons_.value(Name).isEmpty() && Button) Button->click(); else Dialog->reject();
                done_.remove(Dialog);
                return;
            }
        }
        QTimer timer_;
        QSet<QObject*> done_;
    };

    // 화면의 줄에 초점을 두고 그 줄의 원본 위치를 돌려준다.
    inline QModelIndex FocusRow(CmpPanel* Panel, const QString& Name)
    {
        auto* Grid = qobject_cast<CGridView*>(Panel->GetFocusView(Panel->CurrentTabIndex()));
        const auto* Model = Grid ? qobject_cast<CFSModel*>(Grid->BaseModel()) : nullptr;
        if (!Model) return {};
        auto* View = Grid->BaseView();
        for (int At = 0; At < View->modelController()->getGridRowCount(); ++At) {
            View->setFocusedRowIndex(At);
            auto Index = View->focusedRow().modelIndex(0);
            while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Index.model())) Index = Proxy->mapToSource(Index);
            if (Model->GetName(Index) != Name) continue;
            Grid->EnsureKeyboardFocusOnView();
            emit Panel->sig_NotifyPanelActivated();
            return Index;
        }
        return {};
    }

    // 시험용 플러그인 하나를 등록해 패널에 연다. 끝나면 설정과 탭을 되돌린다.
    class PluginCase final
    {
    public:
        PluginCase(QMainWindow* Main, CmpPanel* Panel) : main_(Main), panel_(Panel), saved_(settings::AppSettings().Read(settings::Section::Plugins)),
            previous_(Panel->CurrentTabIndex()) {}
        ~PluginCase()
        {
            while (panel_->CurrentTabIndex() > previous_) panel_->CloseTab();
            settings::AppSettings().Put(settings::Section::Plugins, saved_);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            wfx::Pool()->waitForDone();
            QThreadPool::globalInstance()->waitForDone();
        }
        void Mode(const QByteArray& Words) const { write(".mode", Words); }
        void Target(const QString& Path) const { write(".target", Path.toUtf8()); }
        bool Prepare(const QString& Fixture, const QByteArray& Words = {}, bool Interface = true)
        {
            using namespace plugins;
            binary_ = directory_.filePath("ftps.dll");
            if (!QFile::copy(QCoreApplication::applicationDirPath() + '/' + Fixture + ".dll", binary_)) return false;
            Mode(Words);
            QFile File(binary_);
            if (!File.open(QIODevice::ReadOnly)) return false;
            PluginManifest Manifest;
            Manifest.id_ = "hc.test.panel"; Manifest.version_ = "1"; Manifest.binary_ = "ftps.dll"; Manifest.format_ = PluginFormat::Wfx;
            Manifest.sha256_ = QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256).toHex().toStdString();
            Manifest.extensions_ = {Extension::StorageRead, Extension::StorageWrite};
            Manifest.permissions_ = {Permission::ReadContent, Permission::WriteContent};
            if (Interface) Manifest.permissions_.insert(Permission::UserInterface);
            const auto Path = directory_.filePath("ftps.json");
            QFile Json(Path);
            if (!Json.open(QIODevice::WriteOnly)) return false;
            Json.write(EncodeManifest(Manifest)); Json.close();
            settings::AppSettings().SetPlugins("wfx", QJsonArray{QJsonObject{{"path", binary_}, {"hostEnabled", true}, {"hostManifest", Path},
                {"hostReviewed", settings::JsonObject(EncodeManifest(Manifest))}}});
            return true;
        }
        bool Open()
        {
            // 창을 닫으면 초점이 돌아온다. 사람이 쓸 때처럼 이 패널의 목록에서 시작한다.
            panel_->SetFocusView(panel_->CurrentTabIndex());
            emit panel_->sig_NotifyPanelActivated();
            const int Before = panel_->CurrentTabIndex();
            auto* Action = main_->findChild<QAction*>("hc.menu.wfx.open");
            if (!Action) return false;
            Action->trigger();
            return QTest::qWaitFor([&] { return panel_->CurrentTabIndex() != Before && Ready(); }, 15000)
                && QTest::qWaitFor([&] { const auto At = Mount(); return At && At->Info()->ready_; }, 15000);
        }
        CFSModel* Model() const
        {
            auto* View = Grid();
            return View ? qobject_cast<CFSModel*>(View->BaseModel()) : nullptr;
        }
        CGridView* Grid() const { return qobject_cast<CGridView*>(panel_->GetFocusView(panel_->CurrentTabIndex())); }
        bool Ready() const { const auto* At = Model(); return At && !At->IsLoading(); }
        std::shared_ptr<wfx::Mount> Mount() const { return Model() ? wfx::Mounts::Shared().Find(Model()->WorkspaceLocation()) : nullptr; }
        bool Go(const QString& Shown)
        {
            panel_->ChangeCurrentPath(Shown, {});
            return QTest::qWaitFor([&] { return Ready() && wfx::DisplayPath(panel_->CurrentPath()) == Shown; }, 15000);
        }
        QModelIndex Row(const QString& Name) const
        {
            for (int At = 0; At < Model()->rowCount(); ++At) if (Model()->GetName(Model()->index(At, 0)) == Name) return Model()->index(At, 0);
            return {};
        }
        QModelIndex Focus(const QString& Name) const { return FocusRow(panel_, Name); }
        bool Enter(const QString& Name) const
        {
            if (!Focus(Name).isValid()) return false;
            panel_->ReturnOnCurrentTab(Grid()->BaseView()->focusedRow().modelIndex(0));
            return true;
        }
        // 열 제목으로 찾은 칸의 글자.
        QString Cell(const QString& Name, const QString& Title) const
        {
            const auto Index = Row(Name);
            if (!Index.isValid()) return "(줄 없음)";
            for (int Col = 0; Col < Model()->columnCount(); ++Col)
                if (Model()->headerData(Col, Qt::Horizontal).toString() == Title) return Index.siblingAtColumn(Col).data().toString();
            return "(열 없음)";
        }
        QStringList Titles() const
        {
            QStringList Out;
            for (int Col = 0; Col < Model()->columnCount(); ++Col) Out.append(Model()->headerData(Col, Qt::Horizontal).toString());
            return Out;
        }
        QStringList Calls(const QString& Prefix) const
        {
            QFile File(binary_ + ".calls");
            QStringList Out;
            if (File.open(QIODevice::ReadOnly)) for (const auto& Line : QString::fromUtf8(File.readAll()).split('\n', Qt::SkipEmptyParts)) if (Line.startsWith(Prefix)) Out.append(Line);
            return Out;
        }
        template<class T> T* Find(const char* Name) const { return panel_->findChild<T*>(Name); }
        QMainWindow* main_;
        CmpPanel* panel_;
        QTemporaryDir directory_;
        QString binary_;
        Responder responder_;
    private:
        void write(const char* Suffix, const QByteArray& Bytes) const
        {
            QFile File(binary_ + Suffix);
            if (File.open(QIODevice::WriteOnly)) File.write(Bytes);
        }
        const QJsonValue saved_;
        const int previous_;
    };
}
